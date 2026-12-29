// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "presec_log.h"
#include <assert.h>
#include <stdio.h>
static uint32_t data[RECORD_TOTAL/4+3];
int main(void) {
    Console *mock=(void *)data;
    DiagReport out={0};
    PreRecord r;
    assert(fread(&r,1,sizeof(r),stdin)==sizeof(r) && getchar()==EOF);
    assert(!pre_format(&out,&r,78));
    r.slot[1].smr^=1;
    assert(!pre_format(&out,&r,77));
    r.slot[1].smr^=1;
    assert(pre_format(&out,&r,77));
    assert(!pre_format(&out,&r,77));
    assert(retain(mock,RECORD_TOTAL,&out));
    return fwrite(mock->bytes,1,RECORD_TOTAL,stdout)!=RECORD_TOTAL;
}
