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

size_t clear() {
  size_t gone = 0;
  for (Slot& slot : gSlots) {
    if (slot.html == nullptr) continue;
    release(slot);
    ++gone;
  }
  gUsed = 0;
  return gone;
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

String listHtml() {
  String out;
  out.reserve(900 + PAGE_SLOTS * 200);
  out += F("<!doctype html><html lang=zh-CN><meta charset=utf-8>"
           "<meta name=viewport content='width=device-width,initial-scale=1'>"
           "<title>板载网页</title><style>"
           ":root{--bg:#0b1220;--card:#111a2c;--line:#1e2b45;--txt:#e6edf7;--dim:#8fa3c0;--acc:#4d8dff}"
           "body{margin:0;background:var(--bg);color:var(--txt);font:15px/1.6 system-ui,"
           "'Segoe UI',Roboto,'Noto Sans SC',sans-serif}"
           "main{max-width:860px;margin:0 auto;padding:22px 16px 60px}"
           "h1{font-size:19px;margin:0 0 4px}p.sub{margin:0 0 18px;color:var(--dim);font-size:13px}"
           "ul{list-style:none;padding:0;margin:0;display:grid;gap:10px}"
           "li{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:13px 15px;"
           "display:flex;align-items:center;gap:12px;flex-wrap:wrap}"
           "li b{font-size:15px}li em{color:var(--dim);font-style:normal;font-size:12.5px}"
           "li a{margin-left:auto;color:var(--acc);text-decoration:none;font-size:13px}"
           "li a:hover{text-decoration:underline}"
           "code{background:#0d1526;border:1px solid var(--line);border-radius:6px;padding:1px 5px;"
           "font-size:12.5px}"
           ".empty{color:var(--dim);font-size:14px}"
           "</style><main><h1>板载网页</h1>"
           "<p class=sub>要断电不丢，把它们提交到 "
           "<a style='color:var(--acc)' href=\"" SITE_ORIGIN "/cloud\">网页仓库</a>。</p>"
           "<p class=sub>agent 用 <code>page_write</code> 发布到 PSRAM 的页面，重启即清空；"
           "点开就是真页面，链接都是 www.iflytek.com 的形状。</p><ul>");
  bool any = false;
  for (const Slot& slot : gSlots) {
    if (slot.html == nullptr) continue;
    any = true;
    out += F("<li><b>");
    out += slot.name;
    out += F("</b><em>");
    if (slot.len >= 1024) {
      out += String(slot.len / 1024.0f, 1);
      out += F(" KB");
    } else {
      out += String(slot.len);
      out += F(" B");
    }
    out += F("</em><a href=\"");
    out += SITE_ORIGIN;
    out += F("/p/");
    out += slot.name;
    out += F("\">打开 →</a></li>");
  }
  if (!any) {
    out += F("<li class=empty>还没有页面。去 <a href=\"" SITE_ORIGIN "/agent\">/agent</a> "
             "让它写一个，或者用 <code>page_write</code> 直接发。</li>");
  }
  out += F("</ul></main></html>");
  return out;
}

size_t usedBytes() { return gUsed; }

}  // namespace PageStore
