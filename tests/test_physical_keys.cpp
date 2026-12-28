// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "../package/LapisStandby.h"
#include <cstring>
#define TB520FU_SPMI_READ32(p) (*(p))
#define TB520FU_SPMI_WRITE32(p, v) (*(p) = (v))
#define TB520FU_SPMI_BARRIER() ((void)0)
#include "../package/Tb520fuKeys.h"

using namespace tb520fu_keys;
int main()
{
    LapisWakeFilter wake{};
    assert(!wake.sample(true,true) && !wake.sample(true,true));
    assert(!wake.sample(false,false) && !wake.sample(true,true));
    assert(!wake.sample(true,false) && !wake.sample(true,true));
    assert(!wake.sample(false,true) && !wake.sample(true,true));
    assert(wake.sample(true,true));

    // Every descriptor item uses a one-byte value except End Collection.
    unsigned count = 0, size = 0, bits = 0;
    for (unsigned i = 0; i < sizeof(descriptor);) {
        unsigned tag = descriptor[i++];
        if (tag == 0xc0) continue;
        assert((tag & 3) == 1 && i < sizeof(descriptor));
        unsigned value = descriptor[i++];
        if (tag == 0x75) size = value;
        if (tag == 0x95) count = value;
        if (tag == 0x81) bits += count * size;
    }
    assert(bits == sizeof(Report)*8);
    State state{};
    state.reset();
    uint64_t ms = 0;
    auto check = [&](unsigned raw, unsigned consumer, unsigned mods = 0, unsigned q = 0,
                     bool accepted = true) {
        ms += 15;
        Report r = state.sample(raw, ms);
        assert(r.consumer == consumer && r.modifiers == mods && r.keys[0] == q);
        if (accepted) state.accepted();
    };
    for (unsigned i = 0; i < 110; ++i) check(7, 0); // boot-held keys
    check(0, 0); check(0, 0);
    check(1, 0); check(0, 0); check(0, 0); // bounce
    check(4, 0); check(4, 4); check(4, 4);
    check(2, 4); check(2, 2);
    check(3, 2); check(3, 2);
    check(2, 2); check(2, 2, 9);
    check(2, 2, 9, 0x14, false); // retry rejected Q
    check(2, 2, 9, 0x14);
    check(2, 2, 9); check(2, 2);
    check(0, 2); check(0, 0);
    check(1, 0); check(1, 0);
    for (unsigned i = 0; i < 99; ++i) check(1, 0);
    check(1, 1); check(1, 1); check(0, 1);
    check(0, 0); check(0, 0); // no lock chord after long press
    check(1, 0); check(1, 0);
    state.reset(); // observer fault during press
    check(1, 0); check(1, 0); check(0, 0); check(0, 0);
}
