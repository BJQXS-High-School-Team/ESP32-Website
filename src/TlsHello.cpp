#include "TlsHello.h"

#include <mbedtls/md5.h>
#if __has_include(<mbedtls/version.h>)
#include <mbedtls/version.h>
#endif
#include <stdio.h>
#include <string.h>

namespace {

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

uint32_t be24(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) |
         static_cast<uint32_t>(p[2]);
}

// GREASE values (RFC 8701) are noise in a JA3 fingerprint.
bool isGrease(uint16_t v) {
  return (v & 0x0F0F) == 0x0A0A && ((v >> 8) & 0xFF) == (v & 0xFF);
}

void appendJa3(char* dst, size_t cap, const char* text) {
  const size_t len = strlen(dst);
  if (len + 1 >= cap) return;
  strncat(dst, text, cap - len - 1);
}

void appendJa3Number(char* dst, size_t cap, uint16_t value, bool& first) {
  char tmp[10];
  snprintf(tmp, sizeof(tmp), first ? "%u" : "-%u", value);
  appendJa3(dst, cap, tmp);
  first = false;
}

void md5Hex(const char* input, char* out, size_t outCap) {
  unsigned char digest[16];
  mbedtls_md5_context ctx;
  mbedtls_md5_init(&ctx);
#if defined(MBEDTLS_VERSION_MAJOR) && MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_md5_starts(&ctx);
  mbedtls_md5_update(&ctx, reinterpret_cast<const unsigned char*>(input), strlen(input));
  mbedtls_md5_finish(&ctx, digest);
#else
  mbedtls_md5_starts_ret(&ctx);
  mbedtls_md5_update_ret(&ctx, reinterpret_cast<const unsigned char*>(input), strlen(input));
  mbedtls_md5_finish_ret(&ctx, digest);
#endif
  mbedtls_md5_free(&ctx);

  if (outCap < 33) {
    if (outCap > 0) out[0] = '\0';
    return;
  }
  static const char* kHex = "0123456789abcdef";
  for (int i = 0; i < 16; ++i) {
    out[i * 2] = kHex[digest[i] >> 4];
    out[i * 2 + 1] = kHex[digest[i] & 0x0F];
  }
  out[32] = '\0';
}

void copyName(char* dst, size_t cap, const uint8_t* src, size_t len) {
  if (cap == 0) return;
  if (len > cap - 1) len = cap - 1;
  memcpy(dst, src, len);
  dst[len] = '\0';
}

}  // namespace

bool parseClientHello(const uint8_t* data, size_t length, TlsHello& out) {
  out = TlsHello{};
  if (data == nullptr || length < 4 + 34) return false;
  if (data[0] != 0x01) return false;

  const uint32_t hsLen = be24(data + 1);
  if (hsLen + 4 > length) return false;

  size_t pos = 4;
  const size_t end = 4 + hsLen;
  out.version = be16(data + pos);
  pos += 2;
  pos += 32;  // random
  if (pos >= end) return false;

  const uint8_t sessionIdLen = data[pos++];
  if (pos + sessionIdLen > end) return false;
  pos += sessionIdLen;

  if (pos + 2 > end) return false;
  const uint16_t cipherBytes = be16(data + pos);
  pos += 2;
  if (pos + cipherBytes > end) return false;

  char ja3[220] = {0};
  char versionText[8];
  snprintf(versionText, sizeof(versionText), "%u", out.version);
  appendJa3(ja3, sizeof(ja3), versionText);
  appendJa3(ja3, sizeof(ja3), ",");

  bool firstCipher = true;
  const size_t cipherEnd = pos + cipherBytes;
  while (pos + 2 <= cipherEnd) {
    const uint16_t cipher = be16(data + pos);
    pos += 2;
    if (isGrease(cipher)) continue;
    if (out.cipherCount == 0) out.firstCipher = cipher;
    out.cipherCount++;
    appendJa3Number(ja3, sizeof(ja3), cipher, firstCipher);
  }
  pos = cipherEnd;
  appendJa3(ja3, sizeof(ja3), ",");

  if (pos >= end) {
    out.valid = true;
    // %.32s keeps the compiler quiet under ESP-IDF's -Werror=format-truncation;
    // a JA3 digest is 32 hex chars anyway.
    snprintf(out.ja3, sizeof(out.ja3), "%.32s", ja3);
    return true;
  }

  const uint8_t compressionLen = data[pos++];
  if (pos + compressionLen > end) return false;
  pos += compressionLen;

  char extJa3[140] = {0};
  char curveJa3[80] = {0};
  char pointJa3[24] = {0};
  bool firstExt = true;
  bool firstCurve = true;
  bool firstPoint = true;

  size_t extStart = pos;
  size_t extEnd = end;
  if (pos + 2 <= end) {
    const uint16_t extLen = be16(data + pos);
    extStart = pos + 2;
    extEnd = extStart + extLen;
    if (extEnd > end) extEnd = end;
    pos = extStart;
  }

  while (pos + 4 <= extEnd) {
    const uint16_t extType = be16(data + pos);
    const uint16_t extLen = be16(data + pos + 2);
    pos += 4;
    if (pos + extLen > extEnd) break;
    const uint8_t* ext = data + pos;
    const size_t extBodyLen = extLen;

    if (!isGrease(extType)) {
      out.extensionCount++;
      appendJa3Number(extJa3, sizeof(extJa3), extType, firstExt);
    }

    if (extType == 0x0000 && extBodyLen >= 5) {  // server_name
      size_t p = 2;                              // server name list length
      if (p + 3 <= extBodyLen) {
        p += 1;  // name_type
        const uint16_t nameLen = be16(ext + p);
        p += 2;
        if (p + nameLen <= extBodyLen) copyName(out.sni, sizeof(out.sni), ext + p, nameLen);
      }
    } else if (extType == 0x0010 && extBodyLen >= 3) {  // ALPN
      size_t p = 2;
      while (p + 1 <= extBodyLen) {
        const uint8_t protoLen = ext[p++];
        if (p + protoLen > extBodyLen) break;
        if (out.alpn[0] == '\0') copyName(out.alpn, sizeof(out.alpn), ext + p, protoLen);
        p += protoLen;
      }
    } else if (extType == 0x000A) {  // supported_groups
      size_t p = 2;
      while (p + 2 <= extBodyLen) {
        const uint16_t group = be16(ext + p);
        p += 2;
        if (isGrease(group)) continue;
        appendJa3Number(curveJa3, sizeof(curveJa3), group, firstCurve);
        if (out.curves[0] == '\0') {
          snprintf(out.curves, sizeof(out.curves), "%u", group);
        }
      }
    } else if (extType == 0x000B) {  // ec_point_formats
      size_t p = 1;
      while (p < extBodyLen) {
        appendJa3Number(pointJa3, sizeof(pointJa3), ext[p], firstPoint);
        p++;
      }
    }

    pos += extLen;
  }

  appendJa3(ja3, sizeof(ja3), extJa3[0] ? extJa3 : "");
  appendJa3(ja3, sizeof(ja3), ",");
  appendJa3(ja3, sizeof(ja3), curveJa3[0] ? curveJa3 : "");
  appendJa3(ja3, sizeof(ja3), ",");
  appendJa3(ja3, sizeof(ja3), pointJa3[0] ? pointJa3 : "");

  md5Hex(ja3, out.ja3, sizeof(out.ja3));
  out.handshakeLen = static_cast<uint16_t>(hsLen);
  out.valid = out.sni[0] != '\0' || out.cipherCount > 0;
  return out.valid;
}

const char* tlsVersionName(uint16_t version) {
  switch (version) {
    case 0x0301: return "TLS1.0";
    case 0x0302: return "TLS1.1";
    case 0x0303: return "TLS1.2";
    case 0x0304: return "TLS1.3";
    default: return "TLS?";
  }
}

const char* tlsCipherName(uint16_t cipher) {
  switch (cipher) {
    case 0x1301: return "AES128-GCM-SHA256";
    case 0x1302: return "AES256-GCM-SHA384";
    case 0x1303: return "CHACHA20-SHA256";
    case 0x1304: return "AES128-CCM";
    case 0x1305: return "AES128-CCM8";
    case 0xC02F: return "ECDHE-RSA-AES128-GCM";
    case 0xC030: return "ECDHE-RSA-AES256-GCM";
    case 0xC02B: return "ECDHE-ECDSA-AES128-GCM";
    case 0xC02C: return "ECDHE-ECDSA-AES256-GCM";
    case 0xCCA8: return "ECDHE-RSA-CHACHA20";
    case 0xCCA9: return "ECDHE-ECDSA-CHACHA20";
    case 0x009C: return "RSA-AES128-GCM";
    case 0x009D: return "RSA-AES256-GCM";
    default: return "unknown";
  }
}
