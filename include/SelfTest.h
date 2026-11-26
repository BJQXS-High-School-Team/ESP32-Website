#pragma once

// Starts the optional loopback self check (see SelfTest.cpp). No-op unless
// CAPTURE_SELFTEST is enabled in Config.h.
void selfTestStart();
