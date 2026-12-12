#include "context_core.h"

#include <stdio.h>
#include <string.h>

// How much of one tool result survives a clip. A fetched article's useful part
// is its beginning and its conclusion; the middle is what a model skims anyway,
// and 2 KB per result is small enough that four of them still fit a 4 KB budget.
#define CONTEXT_TOOL_KEEP 2048u

static uint32_t effective_budget(const context_limits_t* limits) {
  if (limits == NULL) return 0;
  uint32_t budget = limits->budget;
  if (limits->hard_cap != 0 && (budget == 0 || limits->hard_cap < budget)) {
    budget = limits->hard_cap;
  }
  return budget;
}

uint32_t context_total(const context_msg_t* msgs, size_t count) {
  if (msgs == NULL) return 0;
  uint32_t total = 0;
  for (size_t i = 0; i < count; ++i) {
    if (!msgs[i].used) continue;
    total += (uint32_t)msgs[i].bytes + CONTEXT_HEADER_BYTES;
  }
  return total;
}

size_t context_utf8_prefix(const char* body, size_t len) {
  if (body == NULL) return 0;
  size_t cut = len;
  // Step back over continuation bytes (10xxxxxx) so the cut lands on a lead
  // byte. A clip that splits a code point shows up as U+FFFD in the prompt and
  // costs tokens for nothing.
  while (cut > 0 && (uint8_t)body[cut] >= 0x80 && (uint8_t)body[cut] < 0xC0) --cut;
  return cut;
}

size_t context_marker(size_t dropped_bytes, char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  if (dropped_bytes == 0) {
    out[0] = '\0';
    return 0;
  }
  const int written = snprintf(out, cap, "\n\n…[省略 %u 字节]\n\n",
                               (unsigned)dropped_bytes);
  if (written <= 0) {
    out[0] = '\0';
    return 0;
  }
  return (written >= (int)cap) ? cap - 1 : (size_t)written;
}

size_t context_history(const size_t* lengths, size_t count, size_t budget, size_t* slots) {
  if (!lengths || !slots) return 0;
  size_t n = 0;
  // Reserve compact excerpts first. Each slot includes any omission marker.
  for (; n < count; ++n) {
    const size_t floor = n < 2 ? 1200 : n < 6 ? 320 : 180;
    const size_t take = lengths[n] < floor ? lengths[n] : floor;
    if (take + 8 > budget) break;
    slots[n] = take;
    budget -= take + 8;
  }
  for (size_t i = 0; i < n && budget; ++i) {
    const size_t extra = lengths[i] - slots[i];
    const size_t add = extra < budget ? extra : budget;
    slots[i] += add;
    budget -= add;
  }
  return n;
}

size_t context_clip(const char* body, size_t len, size_t keep, char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  if (body == NULL || len == 0) {
    out[0] = '\0';
    return 0;
  }
  // Fits as-is: the common case, and it must not pay for a copy it does not
  // need (the caller compares the return value against `len` to decide).
  if (len + 1 <= cap && (keep == 0 || len <= keep)) {
    memcpy(out, body, len);
    out[len] = '\0';
    return len;
  }

  size_t head = (keep == 0) ? len / 2 : keep / 2;
  if (head > context_utf8_prefix(body, head)) head = context_utf8_prefix(body, head);
  if (head >= len) head = len;
  size_t tail = (keep == 0) ? len - head : keep - head;
  if (tail > len - head) tail = len - head;
  // The tail must also start on a lead byte, otherwise the clip begins mid
  // character.
  size_t tail_start = len - tail;
  while (tail_start < len && (uint8_t)body[tail_start] >= 0x80 &&
         (uint8_t)body[tail_start] < 0xC0) {
    ++tail_start;
  }
  tail = len - tail_start;

  char marker[64];
  const size_t marker_len = context_marker(len - head - tail, marker, sizeof(marker));

  const size_t total = head + marker_len + tail;
  if (total + 1 > cap) {
    // Not enough room even for head+marker+tail: cut the tail off rather than
    // return a buffer that overflows.
    size_t room = cap > 1 ? cap - 1 : 0;
    size_t h = head < room ? head : room;
    h = context_utf8_prefix(body, h);
    memcpy(out, body, h);
    out[h] = '\0';
    return h;
  }
  memcpy(out, body, head);
  memcpy(out + head, marker, marker_len);
  memcpy(out + head + marker_len, body + tail_start, tail);
  out[total] = '\0';
  return total;
}

void context_plan(const context_limits_t* limits, const context_msg_t* msgs, size_t count,
                  context_plan_t* out) {
  if (out == NULL) return;
  memset(out, 0, sizeof(*out));
  out->note[0] = '\0';
  if (msgs == NULL || count == 0) {
    snprintf(out->note, sizeof(out->note), "没有可压缩的内容");
    return;
  }

  const uint32_t budget = effective_budget(limits);
  const uint32_t total = context_total(msgs, count);
  out->before = total;
  out->after = total;
  out->keep_from = 0;
  if (budget == 0 || total <= budget) {
    snprintf(out->note, sizeof(out->note), "放得下（%u / %u 字节）", (unsigned)total,
             (unsigned)budget);
    return;
  }

  // Pass 1: clip tool results. They are the largest bodies and the least
  // valuable per byte, so nothing else is touched until they are small.
  uint32_t running = total;
  uint16_t clipped = 0;
  for (size_t i = 0; i < count; ++i) {
    if (!msgs[i].used) continue;
    if (msgs[i].kind != CONTEXT_KIND_TOOL) continue;
    if (msgs[i].bytes <= CONTEXT_TOOL_KEEP) continue;
    running -= (uint32_t)msgs[i].bytes - CONTEXT_TOOL_KEEP;
    ++clipped;
    if (running <= budget) break;
  }

  // Pass 2: drop the oldest unpinned messages until it fits. The newest user
  // turn and every pinned message stay; below CONTEXT_MIN_KEEP there is nothing
  // left to answer with, so the loop stops even when that means overflow.
  uint16_t dropped = 0;
  uint16_t keep_from = 0;
  if (running > budget) {
    for (size_t i = 0; i < count; ++i) {
      if (!msgs[i].used || msgs[i].pinned) continue;
      // Count how many survive after this one, and stop when only the minimum
      // window would remain.
      size_t survivors = 0;
      for (size_t j = i + 1; j < count; ++j) {
        if (msgs[j].used) ++survivors;
      }
      if (survivors < CONTEXT_MIN_KEEP) break;
      running -= (uint32_t)msgs[i].bytes + CONTEXT_HEADER_BYTES;
      ++dropped;
      keep_from = (uint16_t)(i + 1);
      if (running <= budget) break;
    }
  }

  out->after = running;
  out->drop_count = dropped;
  out->clip_count = clipped;
  out->keep_from = keep_from;
  out->compressed = (clipped > 0 || dropped > 0) ? 1 : 0;
  out->overflow = (running > budget) ? 1 : 0;

  if (out->overflow) {
    snprintf(out->note, sizeof(out->note),
             "压缩后仍然超限：%u / %u 字节，只能少给一点上下文",
             (unsigned)running, (unsigned)budget);
  } else {
    snprintf(out->note, sizeof(out->note),
             "压缩 %u 条工具结果、丢弃 %u 条早期消息（%u → %u 字节）",
             (unsigned)clipped, (unsigned)dropped, (unsigned)total, (unsigned)running);
  }
}
