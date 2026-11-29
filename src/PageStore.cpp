#include "PageStore.h"

#include <esp_heap_caps.h>

#include "Config.h"

namespace PageStore {
namespace {

struct Slot {
  char name[PAGE_NAME_MAX] = {0};
  char* html = nullptr;
  size_t len = 0;
};

Slot gSlots[PAGE_SLOTS];
size_t gUsed = 0;

void release(Slot& slot) {
  if (slot.html != nullptr) {
    free(slot.html);
    slot.html = nullptr;
  }
  slot.len = 0;
  slot.name[0] = '\0';
}

// PSRAM first, internal heap as the fallback so the feature still works on a
// board without octal PSRAM.
char* allocPage(size_t bytes) {
  char* p = static_cast<char*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (p == nullptr) p = static_cast<char*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
  return p;
}

Slot* find(const String& name) {
  for (Slot& slot : gSlots) {
    if (slot.html != nullptr && name == slot.name) return &slot;
  }
  return nullptr;
}

Slot* freeSlot() {
  for (Slot& slot : gSlots) {
    if (slot.html == nullptr) return &slot;
  }
  return nullptr;
}

}  // namespace

void begin() {
  for (Slot& slot : gSlots) release(slot);
  gUsed = 0;
  Serial.printf("[pages] registry ready: %u slots, %u KB cap\n", static_cast<unsigned>(PAGE_SLOTS),
                static_cast<unsigned>(PAGE_POOL_BYTES / 1024));
}

bool validName(const String& name) {
  if (name.length() == 0 || name.length() >= PAGE_NAME_MAX) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    const char c = name[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                    c == '.';
    if (!ok) return false;
  }
  return name != "." && name != "..";
}

bool put(const String& name, const String& html, String& err) {
  return put(name, html.c_str(), html.length(), err);
}

bool put(const String& name, const char* html, size_t len, String& err) {
  if (!validName(name)) {
    err = "name must match [a-z0-9._-] and be shorter than " + String(PAGE_NAME_MAX - 1);
    return false;
  }
  if (html == nullptr || len == 0) {
    err = "html is empty";
    return false;
  }
  if (len > PAGE_MAX_BYTES) {
    err = "page is " + String(static_cast<unsigned>(len)) + " B, limit is " +
          String(PAGE_MAX_BYTES) + " B";
    return false;
  }

  Slot* slot = find(name);
  if (slot == nullptr) {
    slot = freeSlot();
    if (slot == nullptr) {
      err = "all " + String(PAGE_SLOTS) + " page slots are used; delete one first";
      return false;
    }
  } else {
    gUsed -= slot->len;
    release(*slot);
  }

  if (gUsed + len > PAGE_POOL_BYTES) {
    err = "page memory full (" + String(static_cast<unsigned>(gUsed)) + "/" +
          String(PAGE_POOL_BYTES) + " B)";
    return false;
  }

  char* copy = allocPage(len + 1);
  if (copy == nullptr) {
    err = "out of memory for " + String(static_cast<unsigned>(len)) + " B";
    return false;
  }
  memcpy(copy, html, len);
  copy[len] = '\0';

  slot->html = copy;
  slot->len = len;
  snprintf(slot->name, sizeof(slot->name), "%s", name.c_str());
  gUsed += slot->len;
  return true;
}

bool get(const String& name, String& html) {
  Slot* slot = find(name);
  if (slot == nullptr) return false;
  html.reserve(slot->len);
  html = String(slot->html);
  return true;
}

bool remove(const String& name) {
  Slot* slot = find(name);
  if (slot == nullptr) return false;
  gUsed -= slot->len;
  release(*slot);
  return true;
}

String listJson() {
  String out;
  out.reserve(64 + PAGE_SLOTS * 40);
  out += '[';
  bool first = true;
  for (const Slot& slot : gSlots) {
    if (slot.html == nullptr) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"name\":\"");
    out += slot.name;
    out += F("\",\"bytes\":");
    out += String(slot.len);
    out += '}';
  }
  out += ']';
  return out;
}

String listText() {
  String out;
  bool any = false;
  for (const Slot& slot : gSlots) {
    if (slot.html == nullptr) continue;
    if (any) out += ", ";
    any = true;
    out += slot.name;
    out += " (";
    if (slot.len >= 1024) {
      out += String(slot.len / 1024.0f, 1);
      out += " KB";
    } else {
      out += String(slot.len);
      out += " B";
    }
    out += ')';
  }
  if (!any) out = "(no pages yet)";
  return out;
}

size_t usedBytes() { return gUsed; }

}  // namespace PageStore
