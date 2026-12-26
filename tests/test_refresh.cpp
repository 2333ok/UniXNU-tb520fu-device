// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "../package/LapisRefresh.h"
using namespace lapis_refresh;
int main() {
    assert(rate(8,66666667)==120 && rate(8,55555556)==144);
    assert(!rate(8,0) && !rate(8,133333333) && !rate(3,25000000));
    uint32_t words[commandBytes/4+1]={};
    for (unsigned fast=0;fast<=1;fast++) {
        commands(words,fast);
        assert(words[0]==0x40390002 && words[16]==0xc0390002);
        assert(words[1]==0xffff10ff && words[17]==0xffff66f2 && !words[18]);
        assert(words[9]==(fast?0xffff80b2u:0xffff91b2u));
        assert(words[11]==(fast?0xffff00b3u:0xffff40b3u));
    }
}
