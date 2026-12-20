#pragma once

#include "NativeText.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "Config.h"

// One line in the LAN chat room. Both strings are already UTF-8 trimmed to a
// size that keeps the whole ring well under 16 KB.
struct ChatMessage {
  uint32_t id = 0;      // monotonically increasing, > 0
  uint32_t ms = 0;      // millis() at insert (only meaningful within one boot)
  uint32_t ts = 0;      // epoch seconds when the clock was real, else 0
  bool restored = false;  // replayed from flash: `ms` is not comparable
  char name[CHAT_NAME_MAX + 1] = {0};
  char text[CHAT_TEXT_MAX + 1] = {0};
};

// A fixed-size ring that is what a reader sees, plus (Phase 2.1) an append-only
// mirror in LittleFS so a reboot no longer wipes the room.
//
// The two are deliberately different shapes. The ring is a fixed window that
// needs no maintenance; the file grows by one record per message and is
// compacted by byte budget, so it is allowed to forget old turns. On boot the
// newest CHAT_CAPACITY records are replayed into the ring and the id counter
// resumes from the last one, which is what stops a browser that was mid-poll
// from seeing ids go backwards.
//
// Persistence is best-effort on purpose: if the filesystem is missing or a write
// fails, the room keeps working in RAM. A chat that dies with the flash is a
// bug; a chat that refuses new messages because the disk is full is a worse one.
class ChatStore {
 public:
  void begin();

  // Replays the persisted tail into the ring. Call after begin() and after
  // StorageService::instance().begin(); a no-op when storage is unavailable.
  void restore();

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

  // True when messages survive a reboot on this build AND the store is mounted.
  bool persistent() const;

 private:
  mutable SemaphoreHandle_t mutex_ = nullptr;
  ChatMessage ring_[CHAT_CAPACITY];
  size_t next_ = 0;     // insertion slot
  size_t used_ = 0;     // 0..CHAT_CAPACITY
  uint32_t nextId_ = 0; // begin() seeds 1 after external BSS initialization
};

extern ChatStore gChat;
