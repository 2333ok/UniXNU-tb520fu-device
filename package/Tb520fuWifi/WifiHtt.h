// SPDX-License-Identifier: BSD-2-Clause-Patent
// Scan receive path adapted from Sm8750Wifi/WifiHtt.h @c5dee36f,
// checked against Linux v6.16 ath12k dp_rx.c, dp_tx.c and dp.h.
#pragma once
#include "WifiWmi.h"

namespace LapisWifi {
struct HttRx {
    struct Ring {
        uint64_t bus;
        unsigned entries, words, id, kind, radio;
    };
    Ring rings[6] = {
        {0,4096,2,5,2,0}, // host -> firmware refill
        {0,2048,2,0,1,1}, {0,2048,2,0,1,2}, // firmware -> RXDMA
        {0,1024,8,7,0,1}, // RXDMA errors
        {0,64,2,1,1,1}, {0,64,2,1,1,2} // monitor status
    };
    volatile uint32_t *ptr;
    uint64_t ptrBus;
    unsigned sent, endpoint, version, management;

    bool plan(Arena &pool)
    {
        ptr = reinterpret_cast<volatile uint32_t *>(arenaAlloc(pool, 48, &ptrBus));
        if (!ptr) return false;
        for (unsigned j=0; j<6; ++j) {
            auto &r = rings[j];
            auto *va = arenaAlloc(pool, r.entries*r.words*4, &r.bus);
            if (!va) return false;
            ptr[j*2] = ptr[j*2+1] = 0;
            if (j && j<4) continue;
            // The firmware manages released buffers. Never repost an address
            // solely on the basis of the refill ring's tail advancing.
            for (unsigned i=0; i+1<r.entries; ++i) {
                uint64_t bus;
                if (!arenaAlloc(pool, 2048, &bus)) return false;
                const unsigned cookie = j ? 0x80000u | ((j-4)<<12) | i : i;
                wmiPut(va, 2*i, uint32_t(bus));
                wmiPut(va, 2*i+1, uint32_t(bus>>32) | (4u<<8) | (cookie<<12));
            }
            dmaMb();
            ptr[j*2] = (r.entries-1)*r.words;
        }
        dmaMb();
        return true;
    }

    unsigned setup(uint8_t *dst, unsigned room) const
    {
        if (room<52 || sent>=6) return 0;
        const auto &r = rings[sent];
        const auto head = ptrBus + 8*sent;
        __builtin_memset(dst,0,52);
        wmiPut(dst,0,0x0b | r.radio<<8 | r.id<<16 | r.kind<<24);
        wmiPut(dst,1,uint32_t(r.bus));
        wmiPut(dst,2,uint32_t(r.bus>>32));
        wmiPut(dst,3,r.entries*r.words | r.words<<16 | (r.kind==1 ? 1u<<25 : 0));
        wmiPut(dst,4,uint32_t(head));
        wmiPut(dst,5,uint32_t(head>>32));
        wmiPut(dst,6,uint32_t(head+4));
        wmiPut(dst,7,uint32_t((head+4)>>32));
        return 52;
    }
};
}
