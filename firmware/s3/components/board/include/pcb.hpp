#pragma once
#include <array>
namespace pcb {
// Same signal order as the 4-bit PCB environment. No bus or reset pin is driven.
constexpr int clk = 12, cmd = 11, d0 = 13, d1 = 14, d2 = 9, d3 = 10;
constexpr std::array<int, 6> signals{clk, cmd, d0, d1, d2, d3};
constexpr bool distinct() {
    for (auto a : signals) {
        unsigned count = 0;
        for (auto b : signals) count += a == b;
        if (count != 1) return false;
    }
    return true;
}
static_assert(distinct(), "SDIO signals must use distinct GPIOs");
}
