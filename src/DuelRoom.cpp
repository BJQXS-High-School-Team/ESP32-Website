#include "DuelRoom.h"

#include <cstdlib>

namespace DuelRoom {
namespace {

// A client that has not said anything for a minute is gone: the phones lock
// their screens by accident all the time, and the other player should not be
// stuck behind a ghost.
constexpr uint32_t kSeenWindowMs = 60000;
constexpr size_t kBlobMax = 2048;

struct Side {
  uint32_t taps = 0;
  uint32_t at = 0;
  uint32_t seen = 0;
};

// The blob is the whole game for turn based titles: a pool table with sixteen
// balls is ~400 bytes, a Connect Four board well under 100.
String gBlob;
uint32_t gBlobSeq = 1;
uint32_t gBlobAt = 0;

Side gA;
Side gB;
uint8_t gWin = 0;
uint32_t gSeq = 0;
uint32_t gLastTouch = 0;

Side& side(uint8_t player) { return player == 2 ? gB : gA; }

bool alive(const Side& s, uint32_t now) {
  return s.seen != 0 && (now - s.seen) < kSeenWindowMs;
}

uint8_t playersNow(uint32_t now) {
  uint8_t n = 0;
  if (alive(gA, now)) ++n;
  if (alive(gB, now)) ++n;
  return n;
}

// {"p":1,"taps":37,"win":0} -- keys are flat, so a scan for the key then a
// number is all the parsing this needs. Returns false when the key is missing.
bool fieldInt(const String& body, const char* key, long& out) {
  const String needle = String("\"") + key + "\":";
  const int at = body.indexOf(needle);
  if (at < 0) return false;
  int i = at + needle.length();
  while (i < static_cast<int>(body.length()) && (body[i] == ' ' || body[i] == '\t')) ++i;
  bool negative = false;
  if (i < static_cast<int>(body.length()) && body[i] == '-') {
    negative = true;
    ++i;
  }
  long value = 0;
  bool any = false;
  while (i < static_cast<int>(body.length()) && body[i] >= '0' && body[i] <= '9') {
    value = value * 10 + (body[i] - '0');
    any = true;
    ++i;
  }
  if (!any) return false;
  out = negative ? -value : value;
  return true;
}

bool fieldTrue(const String& body, const char* key) {
  const String needle = String("\"") + key + "\":";
  const int at = body.indexOf(needle);
  if (at < 0) return false;
  int i = at + needle.length();
  while (i < static_cast<int>(body.length()) && (body[i] == ' ' || body[i] == '\t')) ++i;
  return i < static_cast<int>(body.length()) && body[i] == 't';
}

void bump() { ++gSeq; }

}  // namespace

void begin() {
  gA = Side();
  gB = Side();
  gWin = 0;
  gBlob = "";
  gBlobSeq = 1;
  gBlobAt = 0;
  gSeq = 1;
  gLastTouch = 0;
}

String joinJson() {
  const uint32_t now = millis();
  uint8_t player = 0;
  if (!alive(gA, now)) {
    gA.seen = now;
    player = 1;
  } else if (!alive(gB, now)) {
    gB.seen = now;
    player = 2;
  }
  const uint8_t players = playersNow(now);
  gLastTouch = now;
  bump();

  String out;
  out.reserve(160);
  out += F("{\"ok\":true,\"player\":");
  out += String(static_cast<unsigned>(player));
  out += F(",\"players\":");
  out += String(static_cast<unsigned>(players));
  out += F(",\"seq\":");
  out += String(gSeq);
  out += F(",\"state\":{\"a\":{\"taps\":");
  out += String(gA.taps);
  out += F(",\"at\":");
  out += String(gA.at);
  out += F("},\"b\":{\"taps\":");
  out += String(gB.taps);
  out += F(",\"at\":");
  out += String(gB.at);
  out += F("},\"win\":");
  out += String(static_cast<unsigned>(gWin));
  out += F("}}");
  return out;
}

bool putState(const String& body, String& err) {
  const uint32_t now = millis();
  if (fieldTrue(body, "reset")) {
    gA = Side();
    gB = Side();
    gWin = 0;
    gLastTouch = now;
    bump();
    return true;
  }

  long player = 0;
  if (!fieldInt(body, "p", player) || (player != 1 && player != 2)) {
    err = F("p 必须是 1 或 2");
    return false;
  }
  Side& me = side(static_cast<uint8_t>(player));
  me.seen = now;

  long taps = 0;
  if (fieldInt(body, "taps", taps)) {
    if (taps < 0) taps = 0;
    if (taps > 100000) taps = 100000;
    me.taps = static_cast<uint32_t>(taps);
    me.at = now;
  }

  long win = 0;
  if (fieldInt(body, "win", win) && (win == 1 || win == 2) && gWin == 0) {
    // First announcement wins; a stale replay from the other phone cannot flip
    // a finished round.
    gWin = static_cast<uint8_t>(win);
  }

  gLastTouch = now;
  bump();
  return true;
}

String stateJson(uint32_t since) {
  const uint32_t now = millis();
  String out;
  out.reserve(200);
  if (since == gSeq) {
    out += F("{\"seq\":");
    out += String(gSeq);
    out += F(",\"same\":true,\"players\":");
    out += String(static_cast<unsigned>(playersNow(now)));
    out += '}';
    return out;
  }
  out += F("{\"seq\":");
  out += String(gSeq);
  out += F(",\"players\":");
  out += String(static_cast<unsigned>(playersNow(now)));
  out += F(",\"state\":{\"a\":{\"taps\":");
  out += String(gA.taps);
  out += F(",\"at\":");
  out += String(gA.at);
  out += F("},\"b\":{\"taps\":");
  out += String(gB.taps);
  out += F(",\"at\":");
  out += String(gB.at);
  out += F("},\"win\":");
  out += String(static_cast<unsigned>(gWin));
  out += F("}}");
  return out;
}

uint32_t seq() { return gSeq; }

bool putBlob(const String& body, String& err, int& code) {
  if (body.length() == 0) {
    err = F("空的");
    code = 400;
    return false;
  }
  if (body.length() > kBlobMax) {
    err = F("state 太大了");
    code = 413;
    return false;
  }
  long player = 0;
  if (!fieldInt(body, "p", player) || (player != 1 && player != 2)) {
    err = F("p 必须是 1 或 2");
    code = 400;
    return false;
  }
  const uint32_t now = millis();
  side(static_cast<uint8_t>(player)).seen = now;

  long rev = -1;
  const bool hasRev = fieldInt(body, "rev", rev);
  if (hasRev && rev != 0 && static_cast<uint32_t>(rev) != gBlobSeq) {
    // Someone else moved first: tell the caller the revision it missed instead
    // of overwriting their move.
    err = String(gBlobSeq);
    code = 409;
    return false;
  }

  if (fieldTrue(body, "reset")) {
    gBlob = "";
    gBlobAt = now;
    ++gBlobSeq;
    code = 200;
    return true;
  }

  const int at = body.indexOf("\"state\":");
  if (at < 0) {
    err = F("缺 state");
    code = 400;
    return false;
  }
  int i = at + 8;
  while (i < static_cast<int>(body.length()) && (body[i] == ' ' || body[i] == '\t')) ++i;
  if (i >= static_cast<int>(body.length())) {
    err = F("缺 state");
    code = 400;
    return false;
  }
  // Take the value as it is written: an object or an array. The client decides
  // the shape, the board only remembers the text.
  const char open = body[i];
  const char close = open == '{' ? '}' : (open == '[' ? ']' : 0);
  if (close == 0) {
    err = F("state 必须是对象或数组");
    code = 400;
    return false;
  }
  int depth = 0;
  bool inString = false;
  int end = -1;
  for (int k = i; k < static_cast<int>(body.length()); ++k) {
    const char ch = body[k];
    if (inString) {
      if (ch == '\\') {
        ++k;
      } else if (ch == '"') {
        inString = false;
      }
      continue;
    }
    if (ch == '"') {
      inString = true;
    } else if (ch == open) {
      ++depth;
    } else if (ch == close) {
      if (--depth == 0) {
        end = k;
        break;
      }
    }
  }
  if (end < 0) {
    err = F("state 没有闭合");
    code = 400;
    return false;
  }
  gBlob = body.substring(i, end + 1);
  gBlobAt = now;
  ++gBlobSeq;
  code = 200;
  return true;
}

uint32_t blobSeq() { return gBlobSeq; }

String blobJson(uint32_t since) {
  String out;
  out.reserve(gBlob.length() + 96);
  out += F("{\"seq\":");
  out += String(gBlobSeq);
  out += F(",\"players\":");
  out += String(static_cast<unsigned>(playersNow(millis())));
  if (since == gBlobSeq) {
    out += F(",\"same\":true}");
    return out;
  }
  out += F(",\"at\":");
  out += String(gBlobAt);
  out += F(",\"state\":");
  out += gBlob.length() > 0 ? gBlob : String(F("null"));
  out += '}';
  return out;
}

}  // namespace DuelRoom
