#include "http_metrics.h"
#include <mutex>
namespace {std::mutex gate;http_stats_t metrics{};}
http_stats_t httpMetrics(){std::lock_guard lock(gate);return metrics;}
void recordHttpRequest(uint32_t elapsed,bool error,bool reused){
    std::lock_guard lock(gate);http_stats_record(&metrics,elapsed,error,reused);
}
void recordHttpConnection(){std::lock_guard lock(gate);++metrics.conns;}
