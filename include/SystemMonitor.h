// Samples the board once a second into monitor_core's ring (GOAL.md 20).
//
// The monitor owns one task and reports; it never blocks a service to ask a
// question. Everything here is a read of a counter somebody else already keeps,
// which is why the whole feature costs one task with a 4 KiB stack and a 3.6 KiB
// ring, and why it can stay on for a week.
#ifndef SYSTEMMONITOR_H
#define SYSTEMMONITOR_H

#include "NativeText.h"

#include "monitor_core.h"

class NetManager;


namespace SystemMonitor {

// Starts the sampling task. Returns false only if the task could not be
// created; sampling is best effort and the rest of the firmware does not depend
// on it. The radio and TLS portal are handed in because they are plain objects
// owned by main.cpp, not singletons; passing nullptr just leaves those fields
// unknown.
bool begin(NetManager* net);
void end();

// Latest sample, or a zeroed one with every field unknown before the first tick.
void latest(monitor_sample_t* out);
// Consistent request-owned history; never expose the sampler's mutable ring.
void snapshot(monitor_t* out);

// Called by AiClient when a completion finishes. `ttft_ms` is the time to the
// first text delta, `out_chars` the number of characters delivered. When the
// provider reported its own token counts (`tokens_reported`), those are the
// numbers the page shows and this character count is not used for the token
// total; otherwise out_chars / 3 stands in, and the page says it is an estimate.
void noteAiRun(uint32_t total_ms, uint32_t ttft_ms, uint32_t out_chars, bool failed,
               bool tokens_reported = false);

// The counts a provider put in its usage object: prompt, completion, and the
// cached part of the prompt (billed at a tenth). Fed by AiClient right after
// noteAiRun, only when a usage object was actually seen.
void noteAiUsage(uint32_t prompt_tokens, uint32_t completion_tokens, uint32_t cached_tokens);

// One sample right now, outside the 1 Hz cadence. Used after a run finishes so
// the page sees the new latency without waiting for the next tick.
void sampleNow();

}  // namespace SystemMonitor

#endif  // SYSTEMMONITOR_H
