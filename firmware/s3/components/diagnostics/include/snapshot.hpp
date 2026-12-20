#pragma once
#include <cstddef>
namespace diagnostics {
// Returns bytes written excluding the terminator, or zero on truncation.
size_t snapshot(char* dst, size_t capacity);
}
