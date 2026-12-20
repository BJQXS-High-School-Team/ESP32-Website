#pragma once
#include <stdint.h>
#include <stdbool.h>

// The IP response is refreshed every five seconds. A heartbeat alone cannot
// renew a lease. Unsigned subtraction also covers a wrapping millisecond clock.
static inline bool c5_lease_valid(bool ready, bool received, uint32_t address,
                                  uint32_t last_ms, uint32_t now_ms) {
    return ready && received && address != 0 && (uint32_t)(now_ms - last_ms) < 15000U;
}
