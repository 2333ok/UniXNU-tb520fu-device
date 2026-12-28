// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuPower/WakeTrace.h"
#include <cassert>

int main() {
    using Ring = lapis_power::CapabilityTrace;
    Ring r{};
    Ring::Event e{};
    r.change(0,0,15,0,1); // initial sync
    r.change(3,15,9,0,2);
    r.change(Ring::Did,9,9,0,3);
    assert(!r.end() && !r.read(0,e));
    r.record(Ring::Sleeping,0,0,0,4);
    r.record(Ring::Cancelled,0,0,0,5);
    r.change(Ring::Will,15,9,0,6); // graphics loss, no actual sleep yet
    r.change(Ring::Did,15,9,0,7);
    r.change(Ring::Will,9,0,0,8);
    r.change(Ring::Did,9,0,0,9);
    r.change(Ring::Will,0,9,1,20);
    r.change(Ring::Did,0,9,1,21);
    assert(r.read(6,e) && e.seq == 7 && e.entry == 1 && e.tick == 20);
    assert(e.from == 0 && e.to == 9 && e.kind == Ring::Will);
    assert(r.read(7,e) && e.kind == Ring::Did && e.tick == 21);
    r.change(Ring::Will,9,15,1,22);
    r.change(Ring::Did,9,15,1,23);
    r.record(Ring::PoweredOn,0,0,1,24);
    assert(r.end() == 11 && r.read(9,e) && e.to == 15);
    for (unsigned i=0; i<100; ++i)
        r.change(Ring::Will,0,9,2+i,100+i);
    assert(!r.read(10,e) && !r.read(86,e) && !r.read(111,e));
    for (unsigned i=87; i<111; ++i) {
        assert(r.read(i,e) && e.seq == i+1 && e.entry == i-9 && e.tick == i+89);
    }
}
