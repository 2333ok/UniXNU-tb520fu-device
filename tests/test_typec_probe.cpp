// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic B-088 topology. The only allowed command is a one-byte read.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
static unsigned rd(volatile uint32_t *);
static void wr(volatile uint32_t *, unsigned);
static unsigned barriers;
#define TB520FU_SPMI_READ32(p) rd(p)
#define TB520FU_SPMI_WRITE32(p,v) wr(p,v)
#define TB520FU_SPMI_BARRIER() (++barriers)
#include "../package/Tb520fuPower/TypecProbe.h"
using namespace lapis_power;

static uint32_t core[0x3000/4], cfg[0x4000/4], obs[0x8000/4];
static auto *const channel = obs + 0x4fe0/4; // 639 * 32
static unsigned commands, polls, reads, pending;
static unsigned rd(volatile uint32_t *p) {
    if (p == channel + 2) {
        assert(barriers == commands + reads);
        ++polls;
        if (pending) { --pending; return 0; }
    } else if (p == channel + 6) {
        assert(channel[2] == 1 && barriers == commands + reads + 1);
        ++reads;
    } else {
        const auto addr = uintptr_t(p);
        assert((addr >= uintptr_t(core) && addr < uintptr_t(core)+sizeof(core)) ||
               p == cfg+511 || p == cfg+639);
    }
    return *p;
}
static void wr(volatile uint32_t *p, unsigned value) {
    assert(p == channel && value == 0x080000b0);
    ++commands;
}
int main() {
    sk_arbiter bus{core, obs, cfg, 0};
    core[0] = SK_VERSION_V7_MIN;
    core[1] = 896;
    auto *map = core + SK_APID_MAP/4;
    map[511] = 0x01072b00;
    map[639] = 0x00072b00;
    cfg[511] = 3;
    auto m = inspectTypecMap(bus);
    assert(m.localApid == 639 && m.matches == 2 && m.irqOwners == 8);
    auto reject = [&](TypecMap input) {
        TypecProbe p{};
        p.sample(bus, input);
        assert(!commands && !polls && !reads && p.stopped && !strcmp(p.level(),"unknown"));
    };
    auto bad = m;
    bad.local = 2; reject(bad);
    bad = m; bad.localApid = 511; reject(bad);
    bad = m; bad.first = -1; reject(bad);
    bad = m; bad.localApid = bad.last = 896; reject(bad);
    bus.ee = 3; reject(m); bus.ee = 0;
    core[1] = 895; reject(m); core[1] = 896;
    map[639] ^= 0x100; reject(m); map[639] ^= 0x100;
    cfg[639] = 3; reject(m); cfg[639] = 0;
    map[511] ^= 1u << 24; reject(m); map[511] ^= 1u << 24;

    TypecProbe ok{};
    channel[2] = 1;
    pending = 255;
    for (unsigned i = 0; i < 256; ++i) {
        channel[6] = 0xabcd0000 | i;
        ok.sample(bus,m);
        assert(!ok.stopped && ok.raw == i && !strcmp(ok.result,"ok"));
        assert((!strcmp(ok.level(),"sink-vbus")) == (i == 0x29 || i == 0x2b));
    }
    assert(!strcmp(typecLevel(0x69),"source") && !strcmp(typecLevel(0),"detached"));
    assert(!strcmp(typecLevel(0x21),"unknown") && !strcmp(typecLevel(0x20),"unknown"));
    for (unsigned i = 0; i < 50; ++i) ok.sample(bus,m);
    assert(ok.stopped && commands == 300 && reads == 300 && polls == 555);
    const unsigned errors[] = {0, 3, 5, 9, 0xffffffff};
    for (auto status : errors) {
        TypecProbe p{};
        channel[2] = 1; channel[6] = 0x29;
        p.sample(bus,m);
        assert(!strcmp(p.level(),"sink-vbus"));
        const unsigned before = polls, data = reads;
        channel[2] = status;
        p.sample(bus,m);
        p.sample(bus,m);
        assert(p.stopped && p.samples == 2 && !p.raw && reads == data);
        assert(!strcmp(p.level(),"unknown") && polls-before == (status ? 1u : 256u));
        assert(!strcmp(p.result, !status ? "timeout" : status == 5 ? "denied" : "error"));
    }
    puts("PASS Type-C: B-088 routing, 256 states, strict read, fault stop, sampling cap");
}
