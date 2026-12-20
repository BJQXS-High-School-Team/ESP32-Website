// Host-side test for the S3<->C5 wire codec (coprocessor/protocol/proto_codec.c).
//
// The codec is plain C with no ESP-IDF dependency on purpose: the same file is
// compiled into the C5 firmware, into the S3 firmware and into this test, so a
// framing bug shows up here in a second instead of on two boards over SDIO.
//
//   g++ -std=c++17 -O2 -I coprocessor/protocol -I tests/host
//       tests/host/proto_codec_test.cpp coprocessor/protocol/proto_codec.c
//       -o tests/host/proto_codec_test
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "proto_codec.h"

static int gFailures = 0;

#define CHECK(cond, what)                                    \
  do {                                                       \
    if (!(cond)) {                                           \
      printf("FAIL %s (%s:%d)\n", what, __FILE__, __LINE__); \
      ++gFailures;                                           \
    }                                                        \
  } while (0)

// CRC-16/CCITT-FALSE check value over "123456789" is 0x29B1.
static void test_crc_vector(void) {
  uint16_t ref = 0xffff;
  uint8_t input[PROTO_MAX_FRAME];
  for (size_t i = 0; i < sizeof(input); ++i) {
    input[i] = (uint8_t)(i * 71 + 43);
    ref ^= input[i] << 8;
    for (int bit = 0; bit < 8; ++bit)
      ref = (uint16_t)((ref << 1) ^ ((ref & 0x8000) ? 0x1021 : 0));
    CHECK(proto_crc16(input, i+1) == ref, "CRC matches bitwise reference on every prefix");
  }
  const uint8_t data[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  const uint16_t crc = proto_crc16(data, sizeof(data));
  if (crc != 0x29B1) {
    printf("FAIL crc16/ccitt-false = 0x%04X, want 0x29B1\n", crc);
    ++gFailures;
  }
}

static void test_u16_roundtrip(void) {
  uint8_t buf[2] = {0};
  proto_write_u16(buf, 0xA1B2);
  CHECK(buf[0] == 0xB2 && buf[1] == 0xA1, "u16 is little endian on the wire");
  CHECK(proto_read_u16(buf) == 0xA1B2, "u16 reads back");
}

static void test_encode_decode(void) {
  const uint8_t payload[5] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01};
  uint8_t frame[PROTO_MAX_FRAME] = {0};

  const size_t n =
      proto_encode(frame, sizeof(frame), PROTO_MSG_EVT_STATE, 42, payload, sizeof(payload));
  CHECK(n == PROTO_HEADER_LEN + sizeof(payload) + PROTO_CRC_LEN, "encode returns frame length");

  // The layout is defined in proto_codec.h and both sides include it directly.
  CHECK(proto_read_u16(frame) == PROTO_MAGIC, "magic at offset 0");
  CHECK(frame[2] == PROTO_VERSION, "version at offset 2");
  CHECK(frame[3] == PROTO_MSG_EVT_STATE, "type at offset 3");
  CHECK(proto_read_u16(frame + 4) == 42, "seq at offset 4");
  CHECK(proto_read_u16(frame + 6) == sizeof(payload), "payload_len at offset 6");

  uint8_t type = 0;
  uint16_t seq = 0;
  const uint8_t* out_payload = nullptr;
  size_t out_len = 0;
  CHECK(proto_decode(frame, n, &type, &seq, &out_payload, &out_len), "decode accepts our frame");
  CHECK(type == PROTO_MSG_EVT_STATE, "type survives the round trip");
  CHECK(seq == 42, "seq survives the round trip");
  CHECK(out_len == sizeof(payload), "payload_len survives the round trip");
  CHECK(out_payload == frame + PROTO_HEADER_LEN, "payload pointer lands after the header");
  CHECK(memcmp(out_payload, payload, sizeof(payload)) == 0, "payload bytes survive");
}

static void test_empty_payload(void) {
  uint8_t frame[PROTO_MAX_FRAME] = {0};
  const size_t n = proto_encode(frame, sizeof(frame), PROTO_MSG_HEARTBEAT, 1, nullptr, 0);
  CHECK(n == PROTO_HEADER_LEN + PROTO_CRC_LEN, "an empty payload still gets a CRC frame");

  uint8_t type = 0;
  uint16_t seq = 0;
  const uint8_t* payload = nullptr;
  size_t len = 1;
  CHECK(proto_decode(frame, n, &type, &seq, &payload, &len), "empty payload decodes");
  CHECK(type == PROTO_MSG_HEARTBEAT && seq == 1, "empty payload keeps type and seq");
  CHECK(len == 0, "empty payload reports length 0");
}

static void test_rejects_corruption(void) {
  const uint8_t payload[4] = {1, 2, 3, 4};
  uint8_t frame[PROTO_MAX_FRAME] = {0};
  const size_t n =
      proto_encode(frame, sizeof(frame), PROTO_MSG_DATA, 7, payload, sizeof(payload));

  uint8_t bad[PROTO_MAX_FRAME];
  uint8_t type = 0;
  uint16_t seq = 0;
  const uint8_t* out_payload = nullptr;
  size_t out_len = 0;

  memcpy(bad, frame, n);
  bad[PROTO_HEADER_LEN] ^= 0xFF;  // flip a payload byte, leave the CRC alone
  CHECK(!proto_decode(bad, n, &type, &seq, &out_payload, &out_len),
        "corrupted payload is rejected");

  CHECK(!proto_decode(frame, PROTO_HEADER_LEN + PROTO_CRC_LEN - 1, &type, &seq, &out_payload,
                      &out_len),
        "a frame shorter than header+CRC is rejected");

  memcpy(bad, frame, n);
  bad[0] ^= 0x01;  // magic
  CHECK(!proto_decode(bad, n, &type, &seq, &out_payload, &out_len), "wrong magic is rejected");

  memcpy(bad, frame, n);
  bad[2] = PROTO_VERSION + 1;
  CHECK(!proto_decode(bad, n, &type, &seq, &out_payload, &out_len), "wrong version is rejected");

  // The transport pads frames to a 4-byte multiple. A trailing pad byte must not
  // be mistaken for frame content: the declared length is authoritative.
  memcpy(bad, frame, n);
  CHECK(!proto_decode(bad, n + 1, &type, &seq, &out_payload, &out_len),
        "trailing pad bytes make the frame invalid, so the transport must trim first");
}

static void test_rejects_oversized_payload(void) {
  // A header that claims more bytes than a frame may carry, with a self
  // consistent CRC: the decoder has to refuse on length alone, without reading
  // past the buffer it was given.
  uint8_t frame[PROTO_HEADER_LEN + PROTO_CRC_LEN] = {0};
  proto_write_u16(frame + 0, PROTO_MAGIC);
  frame[2] = PROTO_VERSION;
  frame[3] = PROTO_MSG_DATA;
  proto_write_u16(frame + 4, 1);
  proto_write_u16(frame + 6, (uint16_t)(PROTO_MAX_PAYLOAD + 1));
  proto_write_u16(frame + PROTO_HEADER_LEN,
                  proto_crc16(frame, PROTO_HEADER_LEN));

  uint8_t type = 0;
  uint16_t seq = 0;
  const uint8_t* out_payload = nullptr;
  size_t out_len = 0;
  CHECK(!proto_decode(frame, sizeof(frame), &type, &seq, &out_payload, &out_len),
        "a payload longer than PROTO_MAX_PAYLOAD is rejected");
}

static void test_encode_capacity(void) {
  uint8_t small[PROTO_HEADER_LEN + PROTO_CRC_LEN - 1] = {0};
  CHECK(proto_encode(small, sizeof(small), PROTO_MSG_HEARTBEAT, 1, nullptr, 0) == 0,
        "encode refuses an output buffer that is too small");

  static uint8_t big[PROTO_MAX_PAYLOAD + 1];
  static uint8_t out[PROTO_MAX_FRAME];
  CHECK(proto_encode(out, sizeof(out), PROTO_MSG_DATA, 1, big, sizeof(big)) == 0,
        "encode refuses a payload larger than PROTO_MAX_PAYLOAD");

  // The largest legal frame has to fit exactly.
  static uint8_t max_payload[PROTO_MAX_PAYLOAD];
  const size_t n =
      proto_encode(out, sizeof(out), PROTO_MSG_DATA, 0xFFFF, max_payload, sizeof(max_payload));
  CHECK(n == PROTO_MAX_FRAME, "the maximum frame fills PROTO_MAX_FRAME");
}

// The S3 side mirrors these structs in C++; if one grows, both firmwares have to
// be rebuilt together, and the sizes are what the version handshake guards.
static void test_struct_sizes(void) {
  CHECK(sizeof(proto_ack_t) == 4, "proto_ack_t is 4 bytes");
  CHECK(sizeof(proto_sta_state_t) == 44, "proto_sta_state_t is 44 bytes");
  CHECK(sizeof(proto_scan_entry_t) == 42, "proto_scan_entry_t is 42 bytes");
  CHECK(sizeof(proto_connect_req_t) == 104, "proto_connect_req_t is 104 bytes");
  CHECK(sizeof(proto_ipinfo_t) == 20, "proto_ipinfo_t is 20 bytes");
  CHECK(sizeof(proto_link_stats_t) == 32, "proto_link_stats_t is 32 bytes");
}

int main(void) {
  test_crc_vector();
  test_u16_roundtrip();
  test_encode_decode();
  test_empty_payload();
  test_rejects_corruption();
  test_rejects_oversized_payload();
  test_encode_capacity();
  test_struct_sizes();

  if (gFailures == 0) {
    printf("PASS proto_codec\n");
    return 0;
  }
  printf("FAILED: %d check(s)\n", gFailures);
  return 1;
}
