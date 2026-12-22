#pragma once

#include <stdint.h>

// Minimal host clock for GatewayCookies. The test executable owns the value.
extern int64_t gFakeEspTimerUs;
inline int64_t esp_timer_get_time() { return gFakeEspTimerUs; }
