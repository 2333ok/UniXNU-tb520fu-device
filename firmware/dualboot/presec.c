// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "presec.h"
#include "diag_crc.h"
#include <stddef.h>

_Static_assert(sizeof(PreRecord)==1096, "LPS1 layout");

static int covers(uint32_t m, unsigned sid) {
    return (m>>31) && !((m^sid)&0xffff&~((m>>16)&0x7fff));
}

// Lanai PlatformSecLib skip list. A match is an alias, not owner proof.
static int display(uint32_t m) {
    return covers(m,0x1c00) || covers(m,0x1c01) ||
           covers(m,0x1c04) || covers(m,0x1c06);
}

static int read_word(const PreInput *in, uint32_t off, uint32_t *v) {
    return off <= in->span-4 && in->read(in->context,off,v)==1;
}

static unsigned observe(PreRecord *r, const PreInput *in) {
    if (!in || !in->read || !(in->access&PRE_GR0) || (in->access&~3u) ||
        !in->epoch || (in->el!=1 && in->el!=2) ||
        in->span<4096 || in->span>0x200000 || in->span%4096) return PRE_DENIED;
    r->el=in->el;
    r->epoch=in->epoch;
    // No TTBR, fault clearing, clocks or MMIO writes. Only SCTLR of the
    // unique translated target may be sampled, with an independent grant.
    uint32_t *values[]={&r->cr,&r->id0,&r->id1,&r->id2,&r->gfsr};
    static const unsigned offsets[]={0,0x20,0x24,0x28,0x48};
    for (unsigned pass=0;pass<2;pass++) {
        for (unsigned j=0;j<5;j++) {
            uint32_t v;
            if (!read_word(in,offsets[j],&v)) return PRE_DENIED;
            if (v==UINT32_MAX) return PRE_INVALID;
            if (pass && *values[j]!=v) return PRE_CHANGED;
            *values[j]=v;
        }
        unsigned count=r->id0&255, banks=r->id1&255;
        unsigned pages=2u<<((r->id1>>28)&7);
        if ((r->cr&9) || !(r->id0&(1u<<27)) || !count || count>PRE_GROUPS ||
            banks<2 || banks>128 || (r->id1>>31) || pages>128 ||
            pages+banks>208) return PRE_GEOMETRY;
        for (unsigned i=0;i<count;i++) {
            uint32_t m, t=0;
            if (!read_word(in,0x800+4*i,&m)) return PRE_DENIED;
            if ((m>>31) && !read_word(in,0xc00+4*i,&t)) return PRE_DENIED;
            if (pass && (r->slot[i].smr!=m || r->slot[i].route!=t)) return PRE_CHANGED;
            unsigned type=(t>>16)&3;
            if (m==UINT32_MAX || type==3 || (!type && (t&255)>=banks)) return PRE_INVALID;
            if (!pass) {
                r->slot[i].smr=m;
                r->slot[i].route=t;
                if (covers(m,0x60)) {
                    if (!r->matches) r->first=i;
                    r->matches++;
                }
            }
        }
        if (r->matches!=1) continue;
        PreSlot target=r->slot[r->first];
        r->displayAlias=display(target.smr);
        if (target.route&0x30000) continue;
        r->bank=target.route&255;
        if (!pass) {
            for (unsigned i=0;i<count;i++) {
                PreSlot s=r->slot[i];
                if (i!=r->first && (s.smr>>31) && !(s.route&0x30000) &&
                    (s.route&255)==r->bank) {
                    r->peers++;
                    r->displayPeers+=display(s.smr);
                }
            }
        }
        unsigned off=(pages+r->bank)*4096;
        if (!(in->access&PRE_CB) || off>in->span-4) continue;
        uint32_t ctl;
        if (!read_word(in,off,&ctl)) return PRE_DENIED;
        if (ctl==UINT32_MAX) return PRE_INVALID;
        if (pass && ctl!=r->ctl) return PRE_CHANGED;
        r->ctl=ctl;
    }
    if (r->gfsr) return PRE_GLOBAL_FAULT;
    if (!r->matches) return PRE_NONE;
    if (r->matches>1) return PRE_MULTIPLE;
    PreSlot s=r->slot[r->first];
    if (s.route&0x10000) return PRE_BYPASS;
    if (s.route&0x20000) return PRE_FAULT;
    if (r->ctl==UINT32_MAX) return PRE_ROUTE_ONLY;
    if (!(r->ctl&1)) return PRE_DISABLED;
    if (r->peers) return PRE_SHARED;
    return s.smr&0x7fff0000 ? PRE_MASKED : PRE_TRANSLATED;
}

static uint32_t digest(const PreRecord *r) {
    return crc((const uint8_t *)r,offsetof(PreRecord,checksum));
}

void pre_capture(PreRecord *r, const PreInput *in) {
    if (!r) return;
    volatile uint8_t *p=(volatile uint8_t *)r;
    for (unsigned i=0;i<sizeof(*r);i++) p[i]=0;
    r->first=r->bank=r->ctl=UINT32_MAX;
    r->bytes=sizeof(*r);
    r->state=observe(r,in);
    r->magic=PRE_MAGIC;
    r->checksum=digest(r);
}

int pre_valid(const PreRecord *r) {
    return r && r->magic==PRE_MAGIC && r->bytes==sizeof(*r) &&
           r->state<=PRE_GLOBAL_FAULT && digest(r)==r->checksum;
}
