// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuPower/PdProbe.h"
#include <cassert>
using namespace lapis_power;

constexpr uint32_t sink = 11u << 16, r6 = 0x6301f444, r7 = 0x7301f444;
constexpr uint32_t fixed = (100u << 10) | 300;
constexpr uint32_t pps = 0xc0000000 | (110u << 17) | (33u << 8) | 100;
struct Wire {
    QcomUcsi u{};
    PdProbe p{};
    uint8_t out[544]{}, in[544]{};
    uint32_t entry = 3, n = 0;
    uint64_t now = 1;
    explicit Wire(bool v2 = false) {
        u.version = v2 ? 0x200 : 0x110;
        u.buffer_bytes = v2 ? 528 : 48;
        u.features = 16;
        u.state = kUcsiReady;
        u.rdo = r6;
        n = p.begin(u, entry, out);
    }
    void write(uint32_t lo, uint32_t hi = 0) {
        assert(n == u.buffer_bytes + 16 && ucsi_get32(out+8) == kUcsiOpWrite);
        assert(ucsi_get32(out+20) == lo && ucsi_get32(out+24) == hi);
        ucsi_put32(in+8, kUcsiOpWrite);
        n = p.reply(u, in, 16, entry, now++, out);
        assert(n == 12 && ucsi_get32(out+8) == kUcsiOpRead);
    }
    void read(uint32_t c, uint32_t a=0, uint32_t b=0, uint32_t d=0, uint32_t e=0) {
        ucsi_put32(in+8, kUcsiOpRead);
        ucsi_put32(in+12, u.version);
        ucsi_put32(in+16, c);
        ucsi_put32(in+28, a);
        ucsi_put32(in+32, b);
        ucsi_put32(in+36, d);
        ucsi_put32(in+40, e);
        n = p.reply(u, in, u.buffer_bytes+16, entry, now++, out);
    }
    void ack(uint32_t flags=0) {
        write(kUcsiAckCommand);
        read(kUcsiCciAckComplete | flags);
    }
    void status(uint32_t r=r7, uint32_t s=sink) {
        write(kUcsiStatus);
        read(kUcsiCciCommandComplete | (u.version == 0x200 ? 0x1300 : 0x900), s, r);
        ack();
    }
    void pages() {
        status();
        write(0x810010, 7);
        read(kUcsiCciCommandComplete | 0x1000, fixed, fixed, fixed, fixed);
        ack();
        write(0x4810010, 6);
        read(kUcsiCciCommandComplete | 0xc00, fixed, pps, pps);
        ack();
    }
};
int main() {
    unsigned mv, ma;
    for (unsigned i=0; i<2; ++i) {
        Wire w(i);
        assert(!w.p.begin(w.u, 3, w.out));
        w.pages();
        w.write(kUcsiStatus);
        w.read(kUcsiCciCommandComplete | 0x800, sink, r7);
        assert(!w.p.decoded(mv,ma));
        w.ack();
        assert(!w.n && w.u.state == kUcsiReady && w.u.rdo == r6 && !w.u.status_reads);
        assert(w.p.count == 7 && w.p.decoded(mv,ma) && mv==5000 && ma==3400);
        w.p.rdo |= 1u << 20;
        assert(!w.p.decoded(mv,ma));
    }
    Wire changed;
    changed.pages();
    changed.status(r6);
    assert(changed.p.result == PdProbe::Changed && changed.p.rdo == r6 && !changed.p.decoded(mv,ma));
    Wire f;
    const unsigned fr = (1u<<28) | (200u<<10) | 300;
    f.status(fr);
    f.write(0x810010, 7);
    f.read(kUcsiCciCommandComplete | 0x400, fixed);
    f.ack();
    f.status(fr);
    assert(f.p.decoded(mv,ma) && mv==5000 && ma==2000);
    f.p.rdo = r7;
    assert(!f.p.decoded(mv,ma));
    assert(!PdSupply::parse(0xd0000000).request(r7,mv,ma));
    assert(!PdSupply::parse(pps).request(r7 | 128,mv,ma));
    Wire four;
    four.status(fr);
    four.write(0x810010,7);
    four.read(kUcsiCciCommandComplete | 0x1000, fixed, fixed, fixed, fixed);
    four.ack();
    four.write(0x4810010,6);
    four.read(kUcsiCciCommandComplete);
    four.ack();
    four.status(fr);
    assert(four.p.count == 4 && four.p.decoded(mv,ma));
    Wire late;
    late.pages();
    late.write(kUcsiStatus);
    late.read(kUcsiCciCommandComplete | 0x900, sink, r7);
    late.ack(2);
    assert(late.u.state == kUcsiAskStatus && !late.p.decoded(mv,ma));
    Wire no;
    no.u.features = 0;
    no.status();
    assert(!no.n && no.p.result == PdProbe::Unsupported && no.p.rdo == r7);
    Wire host;
    host.status(0, sink | 1u<<20);
    assert(!host.n && host.p.result == PdProbe::NonPd);
    Wire swapped;
    swapped.pages();
    swapped.status(r7, sink | (1u<<29));
    assert(swapped.p.result == PdProbe::Changed && !swapped.p.decoded(mv,ma));
    Wire invalid;
    invalid.status();
    invalid.write(0x810010,7);
    invalid.read(kUcsiCciCommandComplete | 0x400, pps);
    invalid.ack();
    assert(!invalid.n && invalid.p.result == PdProbe::Malformed);
    Wire bad;
    bad.status();
    bad.write(0x810010,7);
    bad.read(kUcsiCciCommandComplete | 0xff00);
    bad.ack();
    assert(!bad.n && bad.p.result == PdProbe::Malformed);
    Wire err;
    err.status();
    err.write(0x810010,7);
    err.read(kUcsiCciCommandComplete | kUcsiCciNotSupported);
    err.ack();
    assert(!err.n && err.p.result == PdProbe::Rejected);
    Wire change;
    change.write(kUcsiStatus);
    change.read(kUcsiCciBusy | 2);
    assert(!change.n && !change.u.change_pending && ucsi_tick(&change.u,change.out)==12);
    change.read(kUcsiCciCommandComplete | 2);
    change.ack();
    assert(change.p.result == PdProbe::Changed && change.u.state == kUcsiAskStatus && change.u.change_read);
    assert(ucsi_get32(change.out+20) == kUcsiStatus);
    Wire sleep;
    sleep.pages();
    ++sleep.entry;
    sleep.status();
    assert(!sleep.n && sleep.p.cancelled && !sleep.p.decoded(mv,ma));
    Wire timeout;
    timeout.write(kUcsiStatus);
    timeout.read(kUcsiCciBusy);
    timeout.u.polls = kUcsiPollsPerCommand;
    assert(!ucsi_tick(&timeout.u,timeout.out) && timeout.u.state == kUcsiFailed);
    PdEvents events{};
    assert(events.status(3,r6) && events.status(3,r7) && !events.status(3,r7));
    assert(events.voltage(3,4900000) && events.voltage(3,4555000));
    assert(!events.voltage(3,4556000) && events.voltage(3,4655000));
    assert(events.status(4,r7) && events.voltage(4,4655000));
    assert(!events.voltage(4,~0u));
}
