// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 LUT, domain peak utilisation and frame policy adapted from
// UniXNU-tb710fu@87c8a17 Tb710fuCpuFreq.cpp. Frequencies are in kHz.
#pragma once
#include "../Tb520fuA750/Tb710fuPowerPolicy.h"

namespace LapisCpu {
constexpr unsigned slots[] = {2,2,1,3};
constexpr unsigned count = 40;
struct Levels {
    unsigned n, khz[count], row[count];

    void add(unsigned i, uint32_t entry, bool multi) {
        if (i>=count || n>=count || (multi && ((entry>>16)&7)==1)) return;
        unsigned f=frequency(entry);
        unsigned j=n++;
        while (j && khz[j-1]>f) {
            khz[j]=khz[j-1];
            row[j]=row[j-1];
            --j;
        }
        khz[j]=f;
        row[j]=i;
    }
    static unsigned frequency(uint32_t entry) {
        return entry>>30 ? 19200u*(entry&255u) : 300000u;
    }
    unsigned floor(unsigned f) const {
        unsigned j=0;
        while (j+1<n && khz[j]<f) ++j;
        return j;
    }
};

inline bool decode(uint32_t raw,int &temp) {
    if (raw==UINT32_MAX || !(raw&(1u<<21))) return false;
    int v=raw&4095;
    if (v&2048) v-=4096;
    if (v < -400 || v>1500) return false;
    temp=v;
    return true;
}

enum Heat : unsigned { Normal, Warm, Hot, Critical };
inline Heat thermal(Heat previous,int deci,bool valid) {
    // Start one step before Saver CPU caps, with 4 C hysteresis.
    const auto &p=TbPower::thermalPolicies[TbPower::Saver];
    if (!valid || deci>=p.cpuHotTemp || (previous==Critical && deci>=p.cpuHotTemp-40)) return Critical;
    if (deci>=p.cpuWarmTemp || (previous>=Hot && deci>=p.cpuWarmTemp-40)) return Hot;
    if (deci>=780 || (previous>=Warm && deci>=740)) return Warm;
    return Normal;
}

// Preserve the hardware-temperature safety path. Hold the Saver ceiling
// across task migrations and brief cooling between consecutive hot bursts.
struct Envelope {
    unsigned remaining;
    Heat update(Heat instant, bool sustained, int deci) {
        if (instant >= Warm || (sustained && deci >= 680)) remaining = 64;
        else if (remaining) --remaining;
        return instant == Normal && remaining ? Warm : instant;
    }
};

struct Demand {
    unsigned at, down;
    unsigned choose(const Levels &l,unsigned target,unsigned cap) {
        while (target && l.khz[target]>cap) --target;
        if (target>=at || l.khz[at]>cap || ++down>=3) {
            at=target;
            down=0;
        }
        return at;
    }
    unsigned cpu(const Levels &l,unsigned domain,unsigned busy,bool frame,Heat heat) {
        constexpr unsigned hot[]={998400,1344000,1555200,1344000};
        unsigned need=busy>=TbPower::cpuTopPm ? l.khz[l.n-1] :
            static_cast<uint64_t>(l.khz[at])*busy*135/100000;
        unsigned floor=TbPower::policies[TbPower::Balanced].cpuFloorKHz[domain];
        if (frame && busy>=40 && need<floor) need=floor;
        unsigned cap=heat==Normal ? l.khz[l.n-1] : heat==Warm ? TbPower::saverCapKHz[domain] :
                     heat==Hot ? hot[domain] : l.khz[0];
        return choose(l,l.floor(need),cap);
    }
};
inline unsigned utilisation(uint64_t elapsed,uint64_t idle) {
    return idle>=elapsed ? 0 : (elapsed-idle)*1000/elapsed;
}
// Approximate demand at maximum frequency for partially busy, slow cores.
inline unsigned scaled(unsigned busy, unsigned khz, unsigned maxKHz) {
    return busy>=TbPower::cpuTopPm ? busy : busy*khz/maxKHz;
}
inline unsigned l3(unsigned top,unsigned peak,bool frame,bool sustained) {
    unsigned want=peak>=650 ? top : peak*top/650;
    if (frame && want<top*35/100) want=top*35/100;
    if (!frame && !sustained && want>top*60/100) want=top*60/100;
    return want;
}
}
