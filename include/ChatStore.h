#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "Config.h"

// One line in the LAN chat room. Both strings are already UTF-8 trimmed to a
// size that keeps the whole ring well under 16 KB.
struct ChatMessage {
  uint32_t id = 0;      // monotonically increasing, > 0
  uint32_t ms = 0;      // millis() at insert
  char name[CHAT_NAME_MAX + 1] = {0};
  char text[CHAT_TEXT_MAX + 1] = {0};
};

// RAM-only ring buffer shared by every browser on the AP. Reboots wipe it, which
// is the point: the board has no filesystem and the demo should not pretend to.
class ChatStore {
 public:
  void begin();

  // Appends a message, returns its id, or 0 when the text is empty/too long.
  uint32_t add(const String& name, const String& text);

  // Copies messages with id > sinceId (oldest first) into `out`.
  size_t since(uint32_t sinceId, ChatMessage* out, size_t max) const;

  size_t snapshot(ChatMessage* out, size_t max) const;
  uint32_t lastId() const;
  size_t count() const;
  void clear();

  // JSON array of messages newer than `sinceId`, shaped for the chat page.
  String json(uint32_t sinceId) const;

 private:
  mutable SemaphoreHandle_t mutex_ = nullptr;
  ChatMessage ring_[CHAT_CAPACITY];
  size_t next_ = 0;     // insertion slot
  size_t used_ = 0;     // 0..CHAT_CAPACITY
  uint32_t nextId_ = 1;
};

extern ChatStore gChat;
