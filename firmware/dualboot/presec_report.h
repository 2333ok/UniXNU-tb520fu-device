// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <PiDxe.h>
#include <Guid/HobList.h>
#include "presec_epoch.h"
#include "presec.c"
#include "presec_board.h"
#include "presec_log.h"

static EFI_SYSTEM_TABLE *sys;
static EFI_BOOT_SERVICES *bs;
static DiagReport report, envelope;
static void logText(const char *s) { append(&report,s); }
static void show(const char *key, UINT32 v) {
    char hex[9]={0};
    hex8(hex,v);
    logText(key);
    logText(hex);
}
static int equalGuid(const EFI_GUID *a,const EFI_GUID *b) {
    for (unsigned i=0;i<16;i++) if (((const UINT8 *)a)[i]!=((const UINT8 *)b)[i]) return 0;
    return 1;
}
static const LapisHandoff *findSample(const void *list, UINTN bound) {
    EFI_GUID key=LAPIS_PRE_GUID;
    const LapisHandoff *found=NULL;
    const UINT8 *ptr=list;
    if (!ptr || ((UINTN)ptr&7)) return NULL;
    for (unsigned i=0;i<16384 && bound>=8;i++) {
        const EFI_HOB_GENERIC_HEADER *hdr=(const void *)ptr;
        UINTN n=hdr->HobLength;
        if (n<8 || n>bound || (n&7)) return NULL;
        if (hdr->HobType==EFI_HOB_TYPE_END_OF_HOB_LIST) return n==8 ? found : NULL;
        if (hdr->HobType==EFI_HOB_TYPE_GUID_EXTENSION) {
            const EFI_HOB_GUID_TYPE *g=(const void *)ptr;
            if (n<sizeof(*g)) return NULL;
            if (equalGuid(&g->Name,&key)) {
                if (found || n!=sizeof(*g)+sizeof(*found)) return NULL;
                found=(const void *)(g+1);
            }
        }
        ptr+=n;
        bound-=n;
    }
    return NULL;
}

static int render(const LapisHandoff *h, volatile Console *c, unsigned capacity) {
    logText("TB520FU / PRE-SEC   SID 0060   UFS HCI   /   Android menu in 8s\r\n");
    show("Build ",PRE_EPOCH);
    report.status=EFI_NOT_FOUND;
    if (!h) { logText("   NO HOB\r\n"); return 0; }
    const PreRecord *r=&h->record;
    report.status=EFI_COMPROMISED_DATA;
    if (!pre_valid(r) || h->version!=3 || h->ufs.sum!=crc((const uint8_t *)&h->ufs,sizeof(h->ufs)-4) || h->sum!=pre_meta(h) ||
        (r->epoch && r->epoch!=PRE_EPOCH)) {
        logText("   INVALID HOB\r\n");
        return 0;
    }
    show("   EL ",h->el); show("   SCTLR ",h->sctlr);
    show("\r\nReads ",h->reads); show("   failed offset ",h->failed);
    static const char *const names[]={"DENIED","GEOMETRY","INVALID","CHANGED",
        "NONE","MULTIPLE","BYPASS","FAULT","ROUTE_ONLY","DISABLED","TRANSLATED",
        "SHARED","MASKED","GLOBAL_FAULT"};
    logText("\r\nLAPIS PRESEC "); logText(names[r->state]);
    show("   CR ",r->cr); show("   GFSR ",r->gfsr);
    show(" MA ",(r->cr>>16)&15);
    show(" MT ",(r->cr>>20)&1);
    show("\r\nID0 ",r->id0); show("   ID1 ",r->id1); show("   ID2 ",r->id2);
    if (r->state>=PRE_NONE && r->epoch==PRE_EPOCH && r->el==h->el) {
        show("\r\nMatches ",r->matches); show("   slot ",r->first);
        if (r->matches==1 && r->first<PRE_GROUPS) {
            show("   CB ",r->bank);
            show("\r\nSMR ",r->slot[r->first].smr); show("   S2CR ",r->slot[r->first].route);
            show("   display alias ",r->displayAlias);
            show("\r\nPeers ",r->peers); show("   Lanai display peers ",r->displayPeers);
        }
        if (r->ctl!=UINT32_MAX) {
            show("\r\nCB0 SCTLR ",r->ctl);
            logText((r->ctl&1)?"   M=1":"   M=0");
        } else logText(h->failed==0x80000?"\r\nCB0 READ FAILED":"\r\nCB0 NOT SAMPLED");
        unsigned total=0,printed=0;
        for (unsigned i=0;i<PRE_GROUPS;i++) total+=r->slot[i].smr>>31;
        show("\r\nValid ",total);
        logText("   SLOT SMR S2CR");
        for (unsigned i=0;i<PRE_GROUPS;i++) {
            PreSlot slot=r->slot[i];
            if (!(slot.smr>>31)) continue;
            char index[9]={0};
            hex8(index,i);
            logText(printed++%(total<=10?1:6)?" ":"\r\n");
            logText(index+6);
            show(" ",slot.smr); show(" ",slot.route);
        }
        report.status=EFI_SUCCESS;
    }
    static const char *const states[]={"SKIP","CLOCK","DENIED","INVALID","HCE_OFF",
        "FATAL","MCQ","PENDING","RUNNING","STOPPED","NOT_READY","CHANGED"};
    for (unsigned i=0;i<2;i++) {
        const UfsPoint *p=&h->ufs.point[i];
        const uint32_t *w=p->word;
        logText(i?"\r\nHCI B ":"\r\nHCI A ");
        logText(p->state<=U_CHANGE?states[p->state]:"BAD");
        if (w[AHB]==AHB_AUTO_OFF) logText(" AHB HWCG/OFF");
        if (p->failed) show(" at ",p->failed);
        if (p->state==U_SKIP) continue;
        show("\r\nGDSC ",w[GDSC]); show(" AXI ",w[AXI]); show(" AHB ",w[AHB]);
        show(" AGGR ",w[AGGR]); show(" ICE ",w[ICE_CLK]);
        if (w[CAP]==UINT32_MAX) {
            if (w[VER]!=UINT32_MAX) show(" VER ",w[VER]);
            continue;
        }
        show("\r\nCAP ",w[CAP]); show(" VER ",w[VER]); show(" HCE ",w[HCE]);
        show(" HCS ",w[HCS]); show(" CFG ",w[CFG]);
        show("\r\nIS ",w[IRQ]); show(" IE ",w[IE]); show(" DB ",w[DB]); show(" TM ",w[TM]);
        show(" RUN ",w[RUN]); show(" TMR ",w[TMRUN]);
        show("\r\nRING ",w[UTRLBAU]); show(":",w[UTRLBA]);
        show(" TM ",w[UTMRLBAU]); show(":",w[UTMRLBA]);
        show(" AHIT ",w[AHIT]); show(" CNR ",w[UTRLCNR]);
    }
    show("\r\nDelta ",h->ufs.changed);
    logText("   DMA ownership unknown.");
    if (!pre_format(&envelope,r,PRE_EPOCH)) { logText(" FORMAT SKIP\r\n"); return 0; }
    append(&envelope,"LAPIS HCI2 ");
    const uint8_t *raw=(const uint8_t *)&h->ufs;
    for (unsigned i=0;i<sizeof(h->ufs);i++) {
        char digits[]={"0123456789abcdef"[raw[i]>>4],"0123456789abcdef"[raw[i]&15],0};
        append(&envelope,digits);
    }
    append(&envelope,"\r\n");
    uint32_t sig=c->sig,start=c->start,n=c->size;
    show("\r\nConsole sig ",sig); show(" start ",start); show(" size ",n);
    show("\r\nFree ",n<=capacity?capacity-n:0); show(" need ",RECORD_TOTAL);
    static const char *const reasons[]={"READY","BAD_SIG","BOUNDS","FULL","RING","SPACE","FRAME"};
    enum LogGate gate=log_gate(sig,start,n,capacity,&envelope);
    logText("   "); logText(reasons[gate]); logText("\r\n");
    if (gate!=LOG_READY) return 0;
    if (!retain(c,capacity,&envelope)) { logText("RECHECK FAILED\r\n"); return 0; }
    return 1;
}

static int boardReport(void) {
    EFI_GUID hob=HOB_LIST_GUID;
    const void *list=NULL;
    for (UINTN i=0;i<sys->NumberOfTableEntries;i++) {
        EFI_CONFIGURATION_TABLE *t=sys->ConfigurationTable+i;
        if (equalGuid(&t->VendorGuid,&hob)) { list=t->VendorTable; break; }
    }
#ifdef LAPIS_BOARD_RAMOOPS
    return render(findSample(list,0x200000),(volatile Console *)(UINTN)0xa2000000,
                  0x200000-sizeof(Console));
#else
    static UINT32 mock[4096];
    return render(findSample(list,0x200000),(volatile Console *)mock,sizeof(mock)-sizeof(Console));
#endif
}
