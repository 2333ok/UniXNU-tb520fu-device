// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IrisPicture.h"
#include <cassert>
#include <cstring>
#include <initializer_list>

int main() {
    for (unsigned i = 0; i < 8; ++i) for (unsigned j = 0; j < 8; ++j) {
        alignas(16) uint8_t src[2080], dst[2080], expected[2080];
        for (unsigned b=0; b<sizeof src; ++b) src[b]=uint8_t((b*47u) ^ (b>>3) ^ (b*7u>>4));
        for (unsigned n : {1u,2u,3u,4u,5u,7u,8u,11u,15u,16u,17u,63u,64u,65u,127u,255u,511u,512u,886u,1023u}) {
            memset(dst, 0xcd, sizeof dst);
            memset(expected, 0xcd, sizeof expected);
            for (unsigned x=0; x<n; ++x) {
                expected[j+2*x]=0;
                expected[j+2*x+1]=src[i+x];
            }
            iris::expandDepth(dst+j,src+i,n);
            assert(!memcmp(dst, expected, sizeof dst));
            memset(dst, 0xcd, sizeof dst);
            memset(expected, 0xcd, sizeof expected);
            memcpy(expected+j,src+i,n);
            iris::copyLinear(dst+j,src+i,n);
            assert(!memcmp(dst, expected, sizeof dst));
        }
    }
    uint8_t input[32], out[64], back[32];
    for (unsigned i = 0; i < sizeof input; ++i) input[i] = i;
    memset(out, 0xcc, sizeof out);
    memset(back, 0xdd, sizeof back);
    const iris::Picture nv{32, {0,4,4}, {16,4,2}, false};
    const iris::Picture wide{64, {1,9,3}, {32,10,2}, true};
    assert(iris::copyPicture(3,3,nv,input,wide,out));
    assert(out[0] == 0xcc && out[7] == 0xcc && out[31] == 0xcc);
    assert(out[32] == 0 && out[33] == 16 && out[49] == 23 && out[50] == 0xcc);
    out[32] = 0xc0;
    assert(iris::copyPicture(3,3,wide,out,nv,back));
    for (unsigned y = 0; y < 3; ++y) {
        assert(!memcmp(input + y*4, back + y*4, 3));
        assert(back[y*4+3] == 0xdd);
    }
    assert(!memcmp(input + 16, back + 16, 8));
    assert(iris::copyPicture(4,4,nv,input,nv,back));
    assert(!memcmp(input, back, 24));
    auto bad = nv;
    bad.uv.offset = 8;
    assert(!iris::copyPicture(4,4,nv,input,bad,out));
    bad = nv;
    bad.bytes = 23;
    assert(!bad.fits(4,4));
    assert(!nv.fits(UINT32_MAX,UINT32_MAX));
    assert(!nv.fits(0,4));
    assert(!iris::copyPicture(4,4,nv,input,nv,nullptr));
    return 0;
}
