// Skills (GOAL.md §12), the on-device half: a compiled-in catalog plus the one
// bit of runtime state an operator can change.
//
// WHY THE CATALOG IS COMPILED IN
// GOAL.md asks for static plugins with runtime configuration, and a board with
// 7 MB of LittleFS and no interpreter has no other honest option: a skill is
// prompt text plus a tool hint, so it costs a const array in flash and nothing
// at runtime. What IS runtime is which skills are enabled, and that is one byte.
//
// WHAT THIS LAYER DOES NOT DO
// It never builds a prompt on its own: `promptBlock()` answers "which of these
// apply to this question, in what order, and do they fit the budget" through
// protocol/skills_core.c, and returns an empty string when nothing applies, so
// the caller adds nothing rather than an empty heading.
#ifndef SKILLSERVICE_H
#define SKILLSERVICE_H

#include <Arduino.h>

#include "CaptureLog.h"

namespace SkillService {

// Loads the enabled mask from storage. Safe to call with no filesystem: the
// catalog still works, the mask just does not survive a reboot.
bool begin(CaptureLog* log);

bool ready();
bool persistent();

// The index block for this question ("" when no skill matched). Bounded by
// SKILLS_BLOCK_MAX and by the caller's prompt budget.
String promptBlock(const String& question);

// Full body for skill_load: {"ok":true,"id":…,"name":…,"body":…,"tools":[…]},
// or {"ok":false,"message":…} when the id is unknown or disabled.
String bodyJson(const String& id, size_t maxBytes);

// The catalog with each entry's enabled state, for /api/skills and the page.
String listJson();

// Flips one skill. Refuses an unknown id, and refuses to persist when there is
// no filesystem (the page says so rather than pretending).
bool setEnabled(const String& id, bool on, char* why, size_t whyCap);

// 正文也能改（2026-12-09，GOAL §12 的"在线编辑"）：改过的正文存在 LittleFS 的
// `skb<index>` 里，没改过的仍用编译进固件的那一份。上限 1800 字节——现有的条文在
// 300 到 700 字节之间，1800 够写一页检查清单，又不至于让系统提示被一段正文吃掉。
// 改完下一条消息就生效，不需要重启：正文是发请求时现取的，不缓存进 prompt。
#define SKILL_BODY_MAX 1800
bool setBody(const String& id, const String& text, char* why, size_t whyCap);
bool resetBody(const String& id, char* why, size_t whyCap);

// 编辑视图：{"ok":true,"id","name","edited":bool,"bytes","max","body"}。
// `edited` 为真表示这份正文来自存储、不是固件里的。
String bodyTextJson(const String& id);

uint8_t enabledMask();
size_t count();

}  // namespace SkillService

#endif  // SKILLSERVICE_H
