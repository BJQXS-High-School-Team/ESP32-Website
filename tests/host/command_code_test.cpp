#include "CommandCode.h"
#include <cassert>
#include <iostream>

static uint32_t sequence() {
  static uint32_t counter = 0;
  return ++counter;
}

int main() {
  using namespace CommandCode;
  auto header = [](String id, int user = 1) {
    return sessionHeader("commandcode", id, user, sequence);
  };
  const auto first = header("thread12");
  assert(first == "\r\nCommandCode-Session-Id: esp32-1-chat-thread12");
  assert(first == header("thread12"));
  assert(first != header("thread13"));
  assert(first != header("thread12", 2));
  assert(sessionHeader("deepseek", "thread12", 1, sequence).isEmpty());
  assert(header("") != header(""));
  for (auto id : {String("bad\r\nX: test"), String(std::string(300, 'x')), String("bad id")}) {
    const String h = header(id);
    assert(h.startsWith("\r\nCommandCode-Session-Id: esp32-1-run-"));
    assert(h.indexOf('\n', 2) < 0 && h.indexOf('\r', 2) < 0);
  }
  assert(!validKey(""));
  assert(!validKey("Bearer dummy_test_value_123"));
  assert(!validKey("dummy_test_value_123\n"));
  assert(validKey("dummy_test_value_123"));
  const std::string wire = verificationRequest("api.commandcode.ai", "/provider/v1/chat/completions",
      "test-model", "dummy_test_value_123", first).c_str();
  const auto split = wire.find("\r\n\r\n");
  assert(split != std::string::npos);
  const auto body = wire.substr(split + 4);
  assert(wire.find("POST /provider/v1/chat/completions HTTP/1.1\r\nHost: api.commandcode.ai\r\n") == 0);
  assert(wire.find("Authorization: Bearer dummy_test_value_123" + std::string(first.c_str()) + "\r\n") < split);
  assert(wire.find("Content-Length: " + std::to_string(body.size()) + "\r\n\r\n") < split);
  assert(body == R"({"model":"test-model","messages":[{"role":"user","content":"Hi"}],"max_tokens":1,"stream":false})");
  assert(strstr(verificationMessage(401), "401"));
  assert(strstr(verificationMessage(429), "429"));
  std::cout << "PASS Command Code session isolation, key format, request and errors\n";
}
