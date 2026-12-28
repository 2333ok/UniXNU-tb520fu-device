// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuA750/LapisSurfacePrefault.h"
#include <cassert>
static unsigned reads, failAt;
extern "C" int copyin(uint64_t addr, void *out, size_t bytes)
{
    assert(bytes==1 && addr==0x101000+4096*reads);
    *static_cast<uint8_t *>(out)=0;
    return ++reads==failAt;
}
int main()
{
    lapisSurfacePrefault("TerminalHelper",0x101000,4096);
    lapisSurfacePrefault("Terminal",0,4096);
    lapisSurfacePrefault("Terminal",0x101001,4096);
    lapisSurfacePrefault("Terminal",0x101000,4097);
    lapisSurfacePrefault("Terminal",UINT64_MAX-4095,4096);
    assert(reads==0);
    lapisSurfacePrefault("Terminal",0x101000,5*4096);
    assert(reads==5);
    reads=0;
    failAt=2;
    lapisSurfacePrefault("WindowServer",0x101000,4*4096);
    assert(reads==2);
}
