#pragma once
#include "http_stats_core.h"
http_stats_t httpMetrics();
void recordHttpRequest(uint32_t elapsed,bool error,bool reused);
void recordHttpConnection();
