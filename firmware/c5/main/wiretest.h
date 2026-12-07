#pragma once

// 接线诊断入口：正常固件里不会被调用（coproc_main.c 的 C5_WIRETEST 为 0）。
void wiretest_run(void);
