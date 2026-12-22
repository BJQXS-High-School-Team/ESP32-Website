#pragma once
#include "NativeText.h"

namespace CommandCode {
// Only conversation identifiers belong here. Never forward portal login tokens.
inline String sessionHeader(const char* provider, const String& conversation, int owner,
                            uint32_t (*randomWord)()) {
  if (strcmp(provider, "commandcode")) return {};
  bool valid = !conversation.isEmpty() && conversation.length() <= 96;
  for (size_t i = 0; valid && i < conversation.length(); ++i) {
    const char c = conversation[i];
    valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-';
  }
  String header = "\r\nCommandCode-Session-Id: esp32-";
  header += String(owner);
  if (valid) {
    header += "-chat-";
    header += conversation;
  } else {
    char id[40];
    snprintf(id, sizeof id, "-run-%08lx%08lx%08lx%08lx",
             (unsigned long)randomWord(), (unsigned long)randomWord(),
             (unsigned long)randomWord(), (unsigned long)randomWord());
    header += id;
  }
  return header;
}

inline bool validKey(const String& key) {
  if (key.length() < 16 || key.length() > 200) return false;
  for (size_t i = 0; i < key.length(); ++i)
    if (key[i] < 33 || key[i] > 126) return false;
  return true;
}

inline String verificationRequest(const String& host, const String& path, const char* model,
                                  const String& key, const String& header) {
  const String body = String("{\"model\":\"") + model +
      "\",\"messages\":[{\"role\":\"user\",\"content\":\"Hi\"}],\"max_tokens\":1,\"stream\":false}";
  return String("POST ") + path + " HTTP/1.1\r\nHost: " + host +
      "\r\nAuthorization: Bearer " + key +
      header +
      "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
      String(body.length()) + "\r\n\r\n" + body;
}

inline const char* verificationMessage(int status) {
  switch (status) {
    case 200: return "Command Code 已接受密钥和测试请求";
    case 401: return "认证失败（401），请更新 Command Code API Key，只粘贴密钥本身";
    case 402: return "额度不足（402），请检查账户余额";
    case 403: return "访问被拒绝（403），请检查套餐和模型权限";
    case 429: return "请求受限（429），请稍后再试";
    case 400: return "请求被拒绝（400），请检查模型和会话参数";
    default: return "无法确认密钥，请检查网络或上游服务";
  }
}
}
