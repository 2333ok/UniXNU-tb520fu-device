// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board policy with the architecture register reads replaced in the host build.
#include <assert.h>
#include <stdio.h>
#include "presec_board.h"
#include "sim_hci.h"
int simUfs(uint32_t addr,uint32_t *v) { return fakeHci(addr,v); }
uint32_t simPage[0x81000/4];
static unsigned mode, reads;
int LapisLoad(const volatile uint32_t *addr,uint32_t *value) {
    assert(addr>=simPage && addr<simPage+0x81000/4);
    unsigned off=(addr-simPage)*4;
    if (off==0x80000) {
        reads++;
        if (mode==1 && reads==2) return 0;
        *value=(mode==2 && reads==2)?0:1;
        return 1;
    }
    assert(off<4096);
    *value=*addr;
    if (!off && mode==5 && reads) *value^=1u<<18;
    if (off==0xc00 && mode==3 && reads) *value=1;
    return 1;
}
extern void LapisBefore(LapisHandoff *);
int main(void) {
    simPage[0]=0x00290406;
    simPage[8]=0x4c017e6b;
    simPage[9]=0x60000047;
    simPage[10]=0x5111;
    simPage[512]=0x80000060;
    for (unsigned i=1;i<6;i++) {
        simPage[512+i]=0x80001000+i;
        simPage[768+i]=i;
    }
    for (mode=0;mode<=4;mode++) {
        LapisHandoff h;
        reads=0;
        if (mode==4) simPage[512]=0x80010060;
        LapisBefore(&h);
        assert(pre_valid(&h.record) && h.sum==pre_meta(&h));
        if (!mode) {
            assert(h.record.state==PRE_TRANSLATED && h.reads==474);
            assert(fwrite(&h.record,1,sizeof(h.record),stdout)==sizeof(h.record));
        } else if (mode==1) {
            assert(h.record.state==PRE_ROUTE_ONLY && h.failed==0x80000);
        } else if (mode==4) {
            assert(!reads && h.record.state==PRE_ROUTE_ONLY);
        } else {
            assert(h.record.state==PRE_CHANGED && reads==(mode==2?2u:1u));
        }
    }
    simPage[512]=0x80000060;
    LapisHandoff h;
    reads=0;
    LapisBefore(&h);
    assert(h.record.state==PRE_CHANGED && reads==1 && !hciReads);
    mode=0;
    for (unsigned i=0;i<32;i++) {
        reads=0;
        simPage[0]=0x00290406^(1u<<i);
        LapisBefore(&h);
        if (i==18) assert(reads==2 && h.record.state==PRE_TRANSLATED);
        else assert(!reads);
        assert(!hciReads);
    }
    return fflush(stdout)!=0;
}
