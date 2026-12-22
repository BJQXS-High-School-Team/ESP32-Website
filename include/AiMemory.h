#pragma once

#include <cstddef>

namespace AiMemory {
constexpr size_t modelStack = 24 * 1024;
constexpr size_t flashStack = 6 * 1024;
constexpr size_t taskOverhead = 2 * 1024; // two internal TCBs and async request metadata
constexpr size_t networkReserve = 16 * 1024;
constexpr size_t psramHeadroom = 128 * 1024;
constexpr size_t comfortablePsram = 512 * 1024;
constexpr size_t writeReserve = 8 * 1024;

struct WriteWindow { size_t bytes; unsigned pauseMs; };
constexpr WriteWindow writeWindow(size_t free) {
  if (free < writeReserve) return {0, 8};
  if (free < networkReserve) return {256, 8};
  if (free < 32 * 1024) return {512, 2};
  return {1024, 0};
}

struct Budget {
  size_t freeBytes;
  size_t block;
  bool externalReady;
  constexpr bool accepts(size_t free, size_t largest) const {
    return externalReady && free >= freeBytes && largest >= block;
  }
};

constexpr Budget budget(bool externalTls, size_t largestPsram, size_t requested = 0) {
  // External mbedTLS cannot fall back to SRAM. Keep a larger cushion when
  // the external heap is fragmented and ordinary malloc may spill internally.
  const size_t minimum = !externalTls ? 40000 :
      largestPsram >= comfortablePsram ? networkReserve : 28 * 1024;
  return {requested > minimum ? requested : minimum, externalTls ? 8192u : 12288u,
          !externalTls || largestPsram >= psramHeadroom};
}

constexpr Budget beforeWorker(bool externalTls, size_t largestPsram) {
  // Account for the model stack once. Recheck actual free space after creation.
  auto b = budget(externalTls, largestPsram >= modelStack ? largestPsram - modelStack : 0);
  b.freeBytes += flashStack + taskOverhead;
  b.externalReady = b.externalReady && largestPsram >= modelStack;
  return b;
}
}  // namespace AiMemory
