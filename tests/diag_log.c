// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../firmware/dualboot/diag_log.h"
int main(void) {
    DiagReport r={0};
    uint32_t data[8]={0};
    Console *c=(void *)data;
    append(&r,"abc"); append(&r,"def");
    assert(retain(c,12,&r) && retain(c,12,&r));
    assert(c->start==12 && c->size==12 && !memcmp(c->bytes,"abcdefabcdef",12));
    assert(!retain(c,12,&r) && !data[6]);
    c->start=3;
    assert(!retain(c,20,&r));
    c->size=3; c->sig=123;
    assert(!retain(c,20,&r));
    for (int i=0;i<900;i++) append(&r,"abcdef");
    assert(r.truncated && r.used==4095 && strlen(r.text)==4095);
    puts("Report truncation and ramoops append guards PASS");
}
