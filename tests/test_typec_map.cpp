// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic primary-bus v7 tables. Reject every access outside the expected
// metadata, including observer commands and unrelated owner entries.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>

static uint32_t readTable(volatile uint32_t *);
#define TB520FU_SPMI_READ32(p) readTable(p)
#define TB520FU_SPMI_WRITE32(p, v) do { (void)(p); (void)(v); assert(false); } while (0)
#define TB520FU_SPMI_BARRIER() assert(false)
#include "../package/Tb520fuPower/TypecMap.h"

static uint32_t core[0x3000/4], config[0x4000/4], observer;
static unsigned maps, owners;
static uint32_t *const table = core + SK_APID_MAP/4;

static uint32_t readTable(volatile uint32_t *p) {
    if (p == core || p == core + SK_FEATURES/4) return *p;
    if (maps < SK_MAX_APIDS && p == table + maps) {
        ++maps;
        return *p;
    }
    assert(maps && p == config + maps - 1);
    assert(((table[maps-1] >> 8) & 0xfff) == 0x72b);
    ++owners;
    return *p;
}

int main() {
    sk_arbiter bus{core,&observer,config,0};
    auto check = [&](const char *state, unsigned n, unsigned hits) {
        maps = owners = 0;
        const auto m = lapis_power::inspectTypecMap(bus);
        assert(!strcmp(m.state(),state) && maps == n && owners == hits);
        assert(m.matches == hits && !observer);
        return m;
    };
    core[0] = SK_VERSION_V7_MIN;
    core[1] = 0;
    assert(check("invalid",0,0).layout == 2);
    core[1] = SK_MAX_APIDS+1;
    assert(check("invalid",0,0).layout == 2);
    core[1] = 5;
    core[0] = SK_VERSION_V8_MIN;
    assert(check("invalid",0,0).layout == 1);
    core[0] = SK_VERSION_V7_MIN-1;
    assert(check("invalid",0,0).layout == 1);
    core[0] = SK_VERSION_V7_MIN;
    bus.ee = 1;
    assert(check("invalid",0,0).layout == 4);
    bus.ee = 0;
    bus.cnfg = nullptr;
    assert(check("invalid",0,0).layout == 4);
    bus.cnfg = config;
    table[1] = 0x72d00; // PHY
    table[2] = 0x62b00; // other SID
    table[3] = 0x7fd00; // eUSB2 repeater
    table[5] = 0x72b00; // outside primary bus
    auto m = check("absent",5,0);
    assert(!m.layout && m.first == -1 && !m.local && m.localApid == -1);
    table[0] = 0x01072b00;
    config[0] = 0xfffffffbu; // IRQ/write EE3, high bits unrelated
    m = check("foreign",5,1);
    assert(m.first == 0 && m.last == 0 && m.localApid == -1 && m.writers == 8 && m.irqOwners == 8);
    table[4] = 0x72b00;
    m = check("duplicate",5,2);
    assert(m.first == 0 && m.last == 4 && m.local == 1 && m.localApid == 4);
    assert(m.writers == 9 && m.irqOwners == 8);
    config[0] = 0;
    m = check("duplicate",5,2);
    assert(m.local == 2 && m.localApid == -1 && m.writers == 1 && m.irqOwners == 1);
    table[0] = table[4] = table[5] = 0;
    core[1] = 0x80000000u | SK_MAX_APIDS;
    table[SK_MAX_APIDS-1] = 0x72bff;
    m = check("ee0",SK_MAX_APIDS,1);
    assert(m.count == 1024 && m.localApid == 1023 && m.writers == 1 && !m.irqOwners);
    puts("PASS Type-C map: layout, bounds, duplicates, EE masks, no observer I/O");
}
