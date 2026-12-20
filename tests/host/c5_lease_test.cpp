#include "c5_lease.h"
#include <assert.h>
#include <stdio.h>
int main() {
    const uint32_t address = 0x0200000a;
    assert(!c5_lease_valid(false, false, 0, 0, 0));
    assert(!c5_lease_valid(true, true, 0, 1, 2));
    assert(c5_lease_valid(true, true, address, 1, 15000));
    assert(!c5_lease_valid(true, true, address, 1, 15001));
    assert(!c5_lease_valid(false, true, address, 100, 101));
    assert(!c5_lease_valid(true, false, address, 100, 101));
    assert(c5_lease_valid(true, true, address, UINT32_MAX-200, 4));
    assert(!c5_lease_valid(true, true, address, UINT32_MAX-200, 14800));
    puts("PASS C5 DHCP lease and SDIO disconnect");
}
