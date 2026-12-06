// Samples the board once a second into monitor_core's ring (GOAL.md 20).
//
// The monitor owns one task and reports; it never blocks a service to ask a
// question. Everything here is a read of a counter somebody else already keeps,
// which is why the whole feature costs one task with a 4 KiB stack and a 3.6 KiB
// ring, and why it can stay on for a week.
#ifndef SYSTEMMONITOR_H
#define SYSTEMMONITOR_H

#include <Arduino.h>

#include "monitor_core.h"

class NetManager;
class TlsPortal;

namespace SystemMonitor {

// Starts the sampling task. Returns false only if the task could not be
// created; sampling is best effort and the rest of the firmware does not depend
// on it. The radio and TLS portal are handed in because they are plain objects
// owned by main.cpp, not singletons; passing nullptr just leaves those fields
// unknown.
bool begin(NetManager* net, TlsPortal* tls);
void end();

// Latest sample, or a zeroed one with every field unknown before the first tick.
void latest(monitor_sample_t* out);
const monitor_t* ring();

// Called by AiClient when a completion finishes. `ttft_ms` is the time to the
// first text delta, `out_chars` the number of characters delivered (tokens are
// estimated from it — no provider here promises a usage block, and a made-up
// exact token count is worse than an honest approximation).
void noteAiRun(uint32_t total_ms, uint32_t ttft_ms, uint32_t out_chars, bool failed);
void noteAiCache(uint32_t cached_tokens, uint32_t prompt_tokens);

// One sample right now, outside the 1 Hz cadence. Used after a run finishes so
// the page sees the new latency without waiting for the next tick.
void sampleNow();

}  // namespace SystemMonitor

#endif  // SYSTEMMONITOR_H
