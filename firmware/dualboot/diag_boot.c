// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional FV driver. Keep all logging independent of the availability of ConOut.
#define LAPIS_BOOT_REPORT 1
#ifdef LAPIS_PRESEC
#include "presec_report.h"
#else
#include "ufs_diag.c"
#endif
#include <Guid/EventGroup.h>
#include <Protocol/GraphicsOutput.h>
#include <Uefi/UefiInternalFormRepresentation.h>
extern EFI_NARROW_GLYPH gUsStdNarrowGlyphData[];
static EFI_GUID ready = EFI_EVENT_GROUP_READY_TO_BOOT;
static EFI_GUID key = REPORT_GUID, graphics = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_HANDLE self;

static int draw(void) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *g;
    if (EFI_ERROR(bs->LocateProtocol(&graphics,NULL,(VOID **)&g)) || !g->Blt ||
        !g->Mode || !g->Mode->Info) return 0;
    UINTN w=g->Mode->Info->HorizontalResolution, h=g->Mode->Info->VerticalResolution;
    if (w<640 || h<480 || w>8192 || h>8192) return 0;
    UINTN scale=w>=2000 && h>=1500 ? 3 : w>=1500 && h>=1000 ? 2 : 1;
#ifdef LAPIS_PRESEC
    unsigned lines=1;
    for (unsigned i=0;i<report.used;i++) lines+=report.text[i]=='\n';
    while (scale>1 && lines*19*scale>h-32) scale--;
#endif
    UINTN width=w-32, row=19*scale;
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL *buf, bg={32,20,10,0}, fg={249,235,216,0};
    if (EFI_ERROR(bs->AllocatePool(EfiBootServicesData,width*row*sizeof(*buf),(VOID **)&buf))) return 0;
    EFI_STATUS s=g->Blt(g,&bg,EfiBltVideoFill,0,0,0,0,w,h,0);
    const char *p=report.text;
    for (UINTN y=16; !EFI_ERROR(s) && *p && y+row<=h; y+=row) {
        for (UINTN i=0;i<width*row;i++) buf[i]=bg;
        for (UINTN x=0; *p && x+8*scale<=width;) {
            unsigned c=(unsigned char)*p++;
            if (c=='\n') break;
            if (c<32 || c>126) continue;
            const UINT8 *glyph=gUsStdNarrowGlyphData[c-32].GlyphCol1;
            for (UINTN j=0;j<row;j++)
                for (UINTN k=0;k<8*scale;k++)
                    if (glyph[j/scale] & (128>>(k/scale))) buf[j*width+x+k]=fg;
            x+=8*scale;
        }
        s=g->Blt(g,buf,EfiBltBufferToVideo,0,0,16,y,width,row,0);
    }
    bs->FreePool(buf);
    return !EFI_ERROR(s);
}

static void EFIAPI run(EFI_EVENT event, VOID *context) {
    (void)context;
    bs->CloseEvent(event);
    if (report.magic) return;
#ifdef LAPIS_PRESEC
    int saved=boardReport();
#else
    logText("TB520FU   /   UFS read-only diagnostic     Continue in 8 seconds\r\n");
    report.status=entry(self,sys);
    line("RESULT",EFI_ERROR(report.status) ? "CHECK" : "OK");
    field("status",report.status);
    logText("\r\n");
#ifdef LAPIS_BOARD_RAMOOPS
    int saved=retain((volatile Console *)(UINTN)0xa2000000,0x200000-sizeof(Console),&report);
#else
    static UINT32 mock[4096];
    int saved=retain((volatile Console *)mock,sizeof(mock)-sizeof(Console),&report);
#endif
#endif
    logText(saved ? "Console record appended\r\n" : "Console record skipped\r\n");
    report.checksum=crc((UINT8 *)report.text,report.used);
    report.magic=REPORT_MAGIC;
    bs->InstallConfigurationTable(&key,&report);
    int shown=0;
    if (sys->ConOut && sys->ConOut->OutputString) {
        CHAR16 text[96];
        for (UINTN i=0;i<report.used;) {
            unsigned n=0;
            while (i<report.used && n<95) text[n++]=report.text[i++];
            text[n]=0;
            shown=!EFI_ERROR(sys->ConOut->OutputString(sys->ConOut,text));
        }
    }
    if (draw() || shown) bs->Stall(8000000);
}

EFI_STATUS EFIAPI registerReport(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    EFI_EVENT event;
    self=image;
    sys=st;
    bs=st->BootServices;
    return bs->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,run,NULL,&ready,&event);
}
