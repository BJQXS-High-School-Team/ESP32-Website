#pragma once

namespace ModelWorker {
struct Stats {
    unsigned modelStackFree = 0;
    unsigned flashStackFree = 0;
    unsigned flashCalls = 0;
};

// Called by the internal-stack request worker. Returns only after the model
// task exits. A false result means the callback never started.
bool run(void (*process)(void*), void* job, Stats& stats);
}
