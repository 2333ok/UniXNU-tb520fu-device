// SPDX-License-Identifier: BSD-2-Clause-Patent
// Derived from UniXNU-tb710fu@87c8a17 Tb710fuCpuFreq.cpp. Lapis has
// eight logical CPUs. Do not touch DDR, RPMh or TSENS control registers.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSData.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include "CpuPolicy.h"

extern "C" uint64_t lapis_cpu_idle_mach(int);
extern "C" bool native_adreno_fences(uint32_t *,uint32_t *);
extern "C" int tb710fu_a750_temp_deci_c(void);

namespace {
using namespace LapisCpu;
struct Window {
    IOMemoryMap *map;
    uintptr_t va;
    bool open(uint64_t pa,unsigned size) {
        IODeviceMemory *m=IODeviceMemory::withRange(pa,size);
        map=m?m->map(kIOMapAnywhere|kIOMapInhibitCache):nullptr;
        if (m) m->release();
        va=map?map->getVirtualAddress():0;
        return va!=0;
    }
    void close() {
        if (map) map->release();
        map=nullptr;
        va=0;
    }
    uint32_t read(unsigned off) const { return *reinterpret_cast<volatile uint32_t *>(va+off); }
};
struct Domain : Window {
    Levels levels;
    Demand demand;
    unsigned offset, width, voted, changes;
    bool setup(unsigned id) {
        const bool l3=id==4;
        if (!open(l3?0x17d90000ull:0x17d91000ull+4096*id,4096)) return false;
        uint32_t enable=read(0);
        if (enable==UINT32_MAX || !(enable&1)) return false;
        offset=l3?0x90:0x320;
        width=!l3 && (read(0xb0)&1) ? slots[id] : 1;
        unsigned prev=0;
        for (unsigned i=0;i<count;i++) {
            uint32_t row=read(0x100+i*4);
            unsigned f=Levels::frequency(row);
            if (row==UINT32_MAX || !f || f==prev) break;
            if (f>3400000) return false;
            prev=f;
            levels.add(i,row,!l3 && slots[id]>1);
        }
        voted=count;
        if (levels.n<2) return false;
        demand.at=levels.n-1;
        return true;
    }
    void set(unsigned at) {
        if (at==voted) return;
        for (unsigned j=0;j<width;j++)
            *reinterpret_cast<volatile uint32_t *>(va+offset+4*j)=levels.row[at];
        __asm__ volatile("dsb sy" ::: "memory");
        voted=at;
        ++changes;
    }
};
Domain domains[5];
Window banks[2];
unsigned cpuDomain[8], busy[4], mode, samples, invalid, parks, heatCount[4];
int temp, peakTemp;
Heat heat, instant;
Envelope envelope;
bool parked, resetSample;
IOLock *lock;

bool topology() {
    IORegistryEntry *root=IORegistryEntry::fromPath("/cpus",gIODTPlane);
    if (!root) return false;
    OSIterator *it=root->getChildIterator(gIODTPlane);
    root->release();
    if (!it) return false;
    unsigned logical=0,physical=0;
    while (auto *node=OSDynamicCast(IORegistryEntry,it->getNextObject())) {
        auto *id=OSDynamicCast(OSNumber,node->getProperty("logical-cpu-id"));
        auto *reg=OSDynamicCast(OSData,node->getProperty("reg"));
        if (!id || !reg || reg->getLength()<4) continue;
        unsigned c=id->unsigned32BitValue(),mpidr;
        __builtin_memcpy(&mpidr,reg->getBytesNoCopy(),sizeof(mpidr));
        if (c>=8 || (mpidr&~0x700u) || (logical&(1u<<c)) || (physical&(1u<<(mpidr>>8)))) {
            logical=0;
            break;
        }
        logical|=1u<<c;
        physical|=1u<<(mpidr>>8);
        cpuDomain[c]=TbPower::sm8650DomainForMpidr(mpidr);
    }
    it->release();
    return logical==255 && physical==255;
}

bool sample() {
    // live.dts cpuss-0..3 and cpu-* on TSENS0 (1..14), TSENS1 (1..5).
    int high=-400;
    bool valid=true;
    for (unsigned b=0;b<2;b++) {
        for (unsigned id=1;id<=(b?5u:14u);id++) {
            int value=0;
            unsigned tries=0;
            while (tries<3 && !decode(banks[b].read(0xa0+4*id),value)) ++tries;
            if (tries==3) valid=false;
            else if (value>high) high=value;
        }
    }
    temp=high;
    if (high>peakTemp) peakTemp=high;
    if (!valid) ++invalid;
    int gpu=tb710fu_a750_temp_deci_c();
    instant=thermal(instant,gpu>high?gpu:high,valid);
    return valid;
}

void commitVotes() {
    // Raise the shared cache before the cores, lower it after the cores.
    Domain &l=domains[4];
    if (l.voted==count || l.demand.at>l.voted) l.set(l.demand.at);
    for (unsigned d=0;d<4;d++) domains[d].set(domains[d].demand.at);
    l.set(l.demand.at);
}

void releaseMaps() {
    for (auto &d:domains) d.close();
    for (auto &b:banks) b.close();
}

void run(void *,wait_result_t) {
    IOSleep(5000);
    if (!topology()) { IOLog("lapis cpu: invalid topology\n"); return; }
    for (unsigned d=0;d<5;d++) {
        if (!domains[d].setup(d)) { IOLog("lapis cpu: invalid EPSS domain %u\n",d); releaseMaps(); return; }
    }
    if (!banks[0].open(0xc228000,0x1ff) || !banks[1].open(0xc229000,0x1ff)) { releaseMaps(); return; }
    IOLock *gate=IOLockAlloc();
    if (!gate) { releaseMaps(); return; }
    uint64_t last=0, idle[8]={};
    unsigned delay=32,quiet=0;
    uint32_t prev=0;
    TbPower::SustainedLoad load{};
    __atomic_store_n(&lock,gate,__ATOMIC_RELEASE);
    for (;;) {
        IOSleep(delay);
        IOLockLock(gate);
        if (parked) { IOLockUnlock(gate); continue; }
        uint64_t now=mach_absolute_time(),dt=now-last;
        bool fresh=!last || resetSample || !dt || dt>24000000;
        last=now;
        resetSample=false;
        uint64_t util[4]={};
        for (unsigned c=0;c<8;c++) {
            uint64_t t=lapis_cpu_idle_mach(c);
            unsigned u=utilisation(dt,t-idle[c]);
            idle[c]=t;
            unsigned d=cpuDomain[c];
            if (u>util[d]) util[d]=u;
        }
        uint32_t sub=0,ret=0;
        bool frame=native_adreno_fences(&sub,&ret) && (sub!=ret || sub-prev>=2);
        prev=sub;
        if (fresh) { load={}; quiet=0; delay=16; IOLockUnlock(gate); continue; }
        sample();
        unsigned sum=0,peak=0;
        for (unsigned d=0;d<4;d++) {
            busy[d]=util[d];
            auto &w=domains[d];
            unsigned demand=scaled(busy[d],w.levels.khz[w.demand.at],w.levels.khz[w.levels.n-1]);
            sum+=demand;
            if (demand>peak) peak=demand;
        }
        bool sustained=load.update(util) || sum>=2000;
        heat=envelope.update(instant,sustained,temp);
        ++heatCount[instant];
        for (unsigned d=0;d<4;d++) {
            auto &w=domains[d];
            w.demand.cpu(w.levels,d,busy[d],frame,heat);
        }
        auto &l=domains[4];
        unsigned target=l3(l.levels.n-1,peak,frame,sustained);
        unsigned cap=heat==Critical?l.levels.khz[0]:heat>=Hot?960000u:heat==Warm?1344000u:UINT32_MAX;
        l.demand.choose(l.levels,target,cap);
        if (mode==4) commitVotes();
        if (frame || peak>=120 || heat!=Normal) quiet=0;
        else if (quiet<8) ++quiet;
        delay=quiet==8?64:frame||peak>=350||heat!=Normal?16:32;
        ++samples;
        IOLockUnlock(gate);
    }
}
}

extern "C" void lapis_cpu_start() {
    mode=4;
    PE_parse_boot_argn("lapis-cpufreq",&mode,sizeof(mode));
    if (mode!=1 && mode!=4) return;
    thread_t thread=THREAD_NULL;
    if (kernel_thread_start(run,nullptr,&thread)==KERN_SUCCESS) thread_deallocate(thread);
}

extern "C" void lapis_cpu_standby(bool entering) {
    auto *gate=__atomic_load_n(&lock,__ATOMIC_ACQUIRE);
    if (!gate) return;
    IOLockLock(gate);
    if (parked!=entering) {
        parked=entering;
        resetSample=true;
        if (entering) ++parks;
        else { sample(); envelope={}; heat=instant; }
        if (mode==4) {
            for (auto &w:domains) {
                unsigned at=entering || heat!=Normal ? 0 : w.levels.floor(1344000);
                w.demand={at,0};
                if (!entering) w.voted=count;
            }
            commitVotes();
            IOLog("lapis cpu: park=%u rows=%u/%u/%u/%u L3=%u\n",entering,
                domains[0].read(0x320),domains[1].read(0x320),domains[2].read(0x320),
                domains[3].read(0x320),domains[4].read(0x90));
        }
    }
    IOLockUnlock(gate);
}

extern "C" void lapis_cpu_report() {
    auto *gate=__atomic_load_n(&lock,__ATOMIC_ACQUIRE);
    if (!gate) { IOLog("lapis cpu: inactive\n"); return; }
    IOLockLock(gate);
    IOLog("lapis cpu: mode=%u n=%u parks=%u temp=%d peak=%d bad=%u heat=%u sensor=%u hist=%u/%u/%u/%u\n",
        mode,samples,parks,temp,peakTemp,invalid,heat,instant,heatCount[0],heatCount[1],heatCount[2],heatCount[3]);
    for (unsigned d=0;d<5;d++) {
        auto &w=domains[d];
        IOLog("lapis cpu: d%u load=%u vote=%u row=%u live=%u changes=%u range=%u-%u\n",d,
            d<4?busy[d]:0,w.voted<count?w.levels.khz[w.voted]/1000:0,w.read(w.offset),
            d<4?(w.read(0x20)&255)*192/10:0,w.changes,w.levels.khz[0]/1000,w.levels.khz[w.levels.n-1]/1000);
    }
    IOLockUnlock(gate);
}
