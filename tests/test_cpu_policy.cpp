// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuPower/CpuPolicy.h"
#include <cassert>
#include <cstdio>
using namespace LapisCpu;
int main() {
    unsigned ids[]={0,0,3,3,3,1,1,2},counts[4]={};
    for(unsigned i=0;i<8;++i) {
        assert(unsigned(TbPower::sm8650DomainForMpidr(i<<8))==ids[i]);
        ++counts[ids[i]];
    }
    for(unsigned i=0;i<4;i++) assert(slots[i]==counts[i]);
    Levels l{};
    l.add(0,0x40000000|90,true);
    l.add(1,0x40000000|25,true);
    l.add(2,0x40010000|130,true);
    assert(l.n==2 && l.row[0]==1 && l.khz[0]==480000);
    l.add(2,0x40010000|130,false);
    assert(l.n==3 && l.khz[2]==2496000);
    l.add(3,0x40000000|50,true);
    assert(l.floor(950000)==1 && l.floor(9999999)==3);
    assert(utilisation(1000,700)==300 && !utilisation(100,101) && !utilisation(0,0));
    int temp=0;
    assert(!decode(0,temp) && !decode(UINT32_MAX,temp) && !decode((1<<21)|1800,temp));
    assert(decode((1<<21)|4095,temp) && temp==-1);
    assert(decode((1<<21)|875,temp) && temp==875);
    assert(thermal(Normal,779,true)==Normal && thermal(Normal,780,true)==Warm);
    assert(thermal(Warm,740,true)==Warm && thermal(Warm,739,true)==Normal);
    assert(thermal(Normal,820,true)==Hot && thermal(Hot,780,true)==Hot);
    assert(thermal(Hot,870,true)==Critical && thermal(Critical,830,true)==Critical);
    assert(thermal(Normal,500,false)==Critical);
    assert(scaled(500,500000,2500000)==100 && scaled(985,500000,2500000)==985);
    Envelope e{};
    assert(e.update(Normal,false,750)==Normal);
    assert(e.update(Normal,true,679)==Normal);
    assert(e.update(Normal,true,680)==Warm);
    for (unsigned n=0;n<63;++n) assert(e.update(Normal,false,600)==Warm);
    assert(e.update(Normal,false,600)==Normal);
    assert(e.update(Warm,false,780)==Warm);
    assert(e.update(Hot,true,850)==Hot);
    assert(e.update(Critical,false,500)==Critical);
    assert(e.update(Normal,false,500)==Warm);
    Demand d{};
    assert(d.cpu(l,0,1000,false,Normal)==3);
    for(int i=0;i<2;i++) assert(d.cpu(l,0,0,false,Normal)==3);
    assert(d.cpu(l,0,0,false,Normal)==0);
    assert(d.cpu(l,0,100,true,Normal)==2);
    assert(d.cpu(l,0,1000,true,Warm)==1);
    assert(d.cpu(l,0,1000,true,Critical)==0);
    assert(l3(10,1000,false,false)==6 && l3(10,1000,false,true)==10);
    assert(l3(10,0,true,false)==3 && !l3(10,0,false,false));
    for(unsigned i=0;i<4;i++) for(unsigned u=0;u<=1000;u++){
        assert(d.cpu(l,i,u,true,Hot)<l.n);
        assert(d.cpu(l,i,u,true,Critical)==0);
    }
    puts("8 CPUs, EPSS LUT, thermal caps, bad sensors, frame floors and L3 OK");
}
