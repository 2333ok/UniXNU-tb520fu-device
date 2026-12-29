// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../firmware/dualboot/diag_log.h"

static uint32_t data[RECORD_TOTAL/4+6];
int main(int argc,char **argv) {
    DiagReport r={0};
    Console *c=(void *)data;
    if (argc==2) {
        FILE *f=fopen(argv[1],"rb");
        assert(f);
        r.used=fread(r.text,1,sizeof(r.text),f);
        assert(feof(f) && r.used && r.used<sizeof(r.text));
        fclose(f);
        r.status=0x800000000000000eULL;
        assert(retain(c,RECORD_TOTAL,&r));
        return fwrite(c->bytes,1,c->size,stdout)!=c->size;
    }
    assert(log_gate(0,0,0,RECORD_TOTAL,&r)==LOG_FRAME);
    assert(log_gate(1,0,0,RECORD_TOTAL,&r)==LOG_SIG);
    assert(log_gate(CONSOLE_SIG,1,0,RECORD_TOTAL,&r)==LOG_RING);
    assert(log_gate(CONSOLE_SIG,0,2097140,2097140,&r)==LOG_FULL);
    assert(log_gate(CONSOLE_SIG,0,2097141,2097140,&r)==LOG_BOUNDS);
    assert(log_gate(CONSOLE_SIG,1,1,RECORD_TOTAL,&r)==LOG_SPACE);
    c->sig=CONSOLE_SIG; c->size=RECORD_TOTAL; c->start=2;
    assert(!retain(c,RECORD_TOTAL,&r) && c->size==RECORD_TOTAL && c->start==2);
    c->sig=c->size=c->start=0;
    append(&r,"abc"); append(&r,"def");
    assert(!retain(c,RECORD_TOTAL-1,&r) && !c->sig);
    c->size=c->start=3;
    c->sig=CONSOLE_SIG;
    memcpy(c->bytes,"old",3);
    assert(retain(c,RECORD_TOTAL+3,&r) && c->size==RECORD_TOTAL+3);
    assert(c->size==c->start && !memcmp(c->bytes,"oldLPR2A",8));
    for (unsigned i=0;i<3;i++) {
        assert(c->bytes[7+i*RECORD_STRIDE]=='A'+i);
        assert(!memcmp(c->bytes+8,c->bytes+8+i*RECORD_STRIDE,RECORD_STRIDE-5));
    }
    assert(!retain(c,RECORD_TOTAL+3,&r) && !c->bytes[RECORD_TOTAL+3]);
    c->start=0;
    assert(!retain(c,RECORD_TOTAL+3,&r));
    c->size=0; c->sig=123;
    assert(!retain(c,RECORD_TOTAL,&r));
    for (int i=0;i<900;i++) append(&r,"abcdef");
    assert(r.truncated && r.used==4095 && strlen(r.text)==4095);
    c->sig=0;
    assert(retain(c,RECORD_TOTAL,&r) && c->bytes[5]=='1');
    puts("LPR2 bounds, three frames, truncation and append guards PASS");
}
