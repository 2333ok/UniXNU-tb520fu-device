// SPDX-License-Identifier: BSD-2-Clause-Patent
// AAVMF only. Synthetic HOB and private console, with real ReadyToBoot event.
#define LAPIS_PRESEC
#include "diag_boot.c"
#include "sim_hci.h"
#ifdef LAPIS_BOARD_RAMOOPS
#error VM must use private RAM
#endif
static struct {
    EFI_HOB_GUID_TYPE prefix;
    LapisHandoff sample;
    EFI_HOB_GENERIC_HEADER end;
} fixture;
static EFI_CONFIGURATION_TABLE table;
static EFI_SYSTEM_TABLE shadow;
static int simRead(void *ctx, uint32_t off, uint32_t *value) {
    (void)ctx;
    switch (off) {
    case 0x20: *value=(1u<<27)|2; break;
    case 0x24: *value=(5u<<28)|16; break;
    case 0x800: *value=0x80000060; break;
    case 0x804: *value=0x80001c01; break;
    case 0xc00: case 0xc04: *value=3; break;
    default: *value=0;
    }
    return 1;
}
static int sameText(const char *a,const char *b) {
    while (*b) if (*a++!=*b++) return 0;
    return 1;
}
static void EFIAPI noop(EFI_EVENT e,VOID *context) { (void)e; (void)context; }
EFI_STATUS EFIAPI test(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_GUID hguid=LAPIS_PRE_GUID, list=HOB_LIST_GUID;
    LapisHandoff *h=&fixture.sample;
    fixture.prefix.Name=hguid;
    fixture.prefix.Header.HobType=EFI_HOB_TYPE_GUID_EXTENSION;
    fixture.prefix.Header.HobLength=sizeof(fixture.prefix)+sizeof(*h);
    fixture.end.HobLength=8;
    fixture.end.HobType=EFI_HOB_TYPE_END_OF_HOB_LIST;
    PreInput input={simRead,NULL,PRE_EPOCH,1,PRE_GR0,4096};
    pre_capture(&h->record,&input);
    // Exercise maximum display density and a completely full ring.
    hciReads=0; ufs_trace(&h->ufs,fakeHci,1);
    h->ufs.sum=crc((const uint8_t *)&h->ufs,sizeof(h->ufs)-4);
    h->version=3; h->el=1; h->reads=524; h->failed=UINT32_MAX;
    h->record.id0=(1u<<27)|128;
    for (unsigned i=2;i<128;i++) h->record.slot[i]=(PreSlot){0x80001000+i,4};
    h->record.checksum=digest(&h->record);
    h->sum=pre_meta(h);
    static UINT32 full[4096]={CONSOLE_SIG,2,16372,0xdeadbeef};
    if (render(h,(volatile Console *)full,16372) || report.truncated ||
        report.used>4000 || full[3]!=0xdeadbeef || full[1]!=2) return EFI_ABORTED;
    unsigned lines=0,found=0;
    for (unsigned i=0;i<report.used;i++) {
        if (report.text[i]=='\n') lines++;
        if (i+20<report.used && sameText(report.text+i,"7f 8000107f 00000004")) found|=1;
        if (i+4<report.used && sameText(report.text+i,"FULL")) found|=2;
    }
    if (lines>45 || found!=3) return EFI_ABORTED;
    st->ConOut->OutputString(st->ConOut,L"128 SLOTS FULL PASS\r\n");
    report.used=0; envelope.used=0;
    pre_capture(&h->record,&input);
    hciReads=0; ufs_trace(&h->ufs,fakeHci,1);
    h->ufs.sum=crc((const uint8_t *)&h->ufs,sizeof(h->ufs)-4);
    h->version=3; h->el=1; h->reads=18; h->failed=UINT32_MAX;
    h->sum=pre_meta(h);
    if (findSample(&fixture,sizeof(fixture)-1) || findSample(NULL,0) ||
        findSample(&fixture,sizeof(fixture))!=h) return EFI_ABORTED;
    fixture.prefix.Header.HobLength=0;
    if (findSample(&fixture,sizeof(fixture))) return EFI_ABORTED;
    fixture.prefix.Header.HobLength=sizeof(fixture.prefix)+sizeof(*h);
    table.VendorGuid=list; table.VendorTable=&fixture;
    shadow.BootServices=st->BootServices; shadow.ConOut=st->ConOut;
    shadow.NumberOfTableEntries=1; shadow.ConfigurationTable=&table;
    EFI_EVENT event;
    if (EFI_ERROR(registerReport(image,&shadow)) ||
        EFI_ERROR(bs->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,noop,NULL,&ready,&event)) ||
        EFI_ERROR(bs->SignalEvent(event))) return EFI_ABORTED;
    UINT32 sum;
    if (report.status || report.magic!=REPORT_MAGIC || report.truncated ||
        EFI_ERROR(bs->CalculateCrc32(report.text,report.used,&sum)) || sum!=report.checksum ||
        envelope.status!=PRE_ROUTE_ONLY || !envelope.used) return EFI_ABORTED;
    st->ConOut->OutputString(st->ConOut,L"LAPIS HOB CRC PASS\r\n");
    for (;;) bs->Stall(100000);
}
