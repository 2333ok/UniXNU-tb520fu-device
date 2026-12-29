// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "sm8650_stream.h"

static LapisStream stream;
static volatile uint32_t *reg(unsigned off) {
    return reinterpret_cast<volatile uint32_t *>(0x15000000ull+off);
}
static uint32_t read32(unsigned off) {
    uint32_t v = *reg(off);
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
}
static void write32(unsigned off,uint32_t v) {
    *reg(off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}
extern "C" int mapStream(uint64_t phys) {
    return attach(stream,reinterpret_cast<uint64_t *>(phys),phys,read32,write32,[=]() {
        for (unsigned i=0; i<16384; i+=64)
            __asm__ volatile("dc civac, %0" :: "r"(phys+i) : "memory");
        __asm__ volatile("dsb sy" ::: "memory");
    },18u);
}
extern "C" int unmapStream(void) {
    return detach(stream,read32,write32);
}
