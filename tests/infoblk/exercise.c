// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "model.h"
#ifdef LAPIS_VM
#include <Uefi.h>
#else
#include <stdio.h>
#endif

static uint8_t label[LABEL_MAX+1];
static uint8_t snapshot[sizeof(Fixture)];
static const uint64_t a = UINT64_C(0x1122334455667788), b = UINT64_C(0x8877665544332211);

static void save(const Fixture *f) {
    for (size_t i=0; i<sizeof(*f); ++i) snapshot[i] = ((const uint8_t *)f)[i];
}

static int unchanged(const Fixture *f) {
    for (size_t i=0; i<sizeof(*f); ++i)
        if (((const uint8_t *)f)[i] != snapshot[i]) return 0;
    return 1;
}

static int consume(Fixture *f, size_t n) {
    return consume_private(f->page, PAGE_BYTES, f->stream, HOB_BYTES, n, a, b);
}

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int reject(Fixture *f, size_t n) {
    save(f);
    return !consume(f,n) && unchanged(f);
}

static int exercise(Fixture *f, size_t n) {
    for (size_t i=0; i<sizeof(*f); ++i) ((uint8_t *)f)[i] = 0;
    for (size_t i=0; i<PAGE_BYTES; ++i) {
        f->before[i] = 0xa5;
        f->after[i] = 0x5a;
    }
    for (size_t i=0; i<sizeof(label); ++i) label[i] = 'A'+i%26;
    save(f);
    CHECK(!init_private(f,label,0) && !init_private(f,label,LABEL_MAX+1));
    CHECK(!init_private(f,label,SIZE_MAX) && !init_private(f,0,n));
    label[n-1] = 0;
    CHECK(!init_private(f,label,n) && unchanged(f));
    label[n-1] = 'A'+(n-1)%26;
    f->stream[39] = 1;
    CHECK(!init_private(f,label,n));
    f->stream[39] = 0;
    CHECK(unchanged(f));
    f->page[PAGE_BYTES-1] = 1;
    CHECK(!init_private(f,label,n));
    f->page[PAGE_BYTES-1] = 0;
    CHECK(unchanged(f));
    CHECK(init_private(f,label,n));
    CHECK(read64(f->stream+24) == (uintptr_t)f->page);
    CHECK(read64(f->page+8) == (uintptr_t)(f->page+TAIL));
    for (size_t i=0; i<n; ++i) CHECK(f->page[TAIL+i] == label[i]);
    CHECK(!f->page[TAIL+n]);
    save(f);
    CHECK(!init_private(f,label,n) && unchanged(f));
    CHECK(!consume_private(f->page,PAGE_BYTES,f->stream,HOB_BYTES,n,a,0));
    CHECK(!consume_private(f->page,PAGE_BYTES,f->stream+1,HOB_BYTES,n,a,b));
    CHECK(!consume_private(f->page+1,PAGE_BYTES,f->stream,HOB_BYTES,n,a,b));
    CHECK(!consume_private(f->page,PAGE_BYTES-1,f->stream,HOB_BYTES,n,a,b));
    CHECK(!consume_private(f->page,PAGE_BYTES,f->page,HOB_BYTES,n,a,b));
    CHECK(!consume_private(f->page,PAGE_BYTES,f->stream,HOB_BYTES+32,n,a,b));
    for (size_t i=0; i<HOB_BYTES; ++i)
        CHECK(!consume_private(f->page,PAGE_BYTES,f->stream,i,n,a,b));
    CHECK(unchanged(f));
    CHECK(reject(f,0) && reject(f,n+1) && reject(f,SIZE_MAX));
    for (size_t i=0; i<HOB_BYTES; ++i) {
        f->stream[i] ^= 1;
        CHECK(reject(f,n));
        f->stream[i] ^= 1;
    }
    uintptr_t p = (uintptr_t)f->page;
    uint64_t wrong[] = {0, p-1, p+8, p+TAIL-1, p+TAIL+1, p+PAGE_BYTES-1,
                        p+PAGE_BYTES, UINT64_MAX};
    for (size_t i=0; i<sizeof(wrong)/sizeof(*wrong); ++i) {
        write64(f->page+8,wrong[i]);
        CHECK(reject(f,n));
        write64(f->page+8,p+TAIL);
        write64(f->stream+24,wrong[i]);
        CHECK(reject(f,n));
        write64(f->stream+24,p);
    }
    size_t offsets[] = {0,4,16,0x70,0x98,TAIL-1,TAIL,TAIL+n-1,TAIL+n,PAGE_BYTES-1};
    for (size_t i=0; i<sizeof(offsets)/sizeof(*offsets); ++i) {
        uint8_t *field = f->page+offsets[i];
        uint8_t old = *field;
        *field = old ? 0 : 1;
        CHECK(reject(f,n));
        *field = old;
    }
    save(f);
    CHECK(consume(f,n));
    // Compare every byte against an independently constructed expected result.
    for (unsigned i=0; i<8; ++i) {
        snapshot[PAGE_BYTES+0x70+i] = 0x88-0x11*i;
        snapshot[PAGE_BYTES+0x98+i] = 0x11+0x11*i;
    }
    CHECK(unchanged(f) && reject(f,n));
    for (size_t i=0; i<PAGE_BYTES; ++i)
        CHECK(f->before[i] == 0xa5 && f->after[i] == 0x5a);
    return 0;
}

static int run(Fixture *f) {
    int rc = exercise(f,1);
    if (!rc) rc = exercise(f,37);
    if (!rc) rc = exercise(f,LABEL_MAX);
    return rc;
}

#ifdef LAPIS_VM
EFI_STATUS EFIAPI entry(EFI_HANDLE image, EFI_SYSTEM_TABLE *sys) {
    (void)image;
    EFI_PHYSICAL_ADDRESS addr = 0;
    EFI_BOOT_SERVICES *bs = sys->BootServices;
    UINTN count = (sizeof(Fixture)+PAGE_BYTES-1)/PAGE_BYTES;
    if (EFI_ERROR(bs->AllocatePages(AllocateAnyPages,EfiLoaderData,count,&addr)))
        return EFI_OUT_OF_RESOURCES;
    int rc = run((Fixture *)(UINTN)addr);
    EFI_STATUS released = bs->FreePages(addr,count);
    sys->ConOut->OutputString(sys->ConOut, rc || EFI_ERROR(released)
        ? L"LAPIS PRIVATE INFOBLK FAIL\r\n" : L"LAPIS PRIVATE INFOBLK PASS\r\n");
    return rc ? EFI_ABORTED : released;
}
#else
_Alignas(PAGE_BYTES) static Fixture arena;
int main(int argc, char **argv) {
    // Binary fixture for the independent Python HOB parser, piped only.
    if (argc == 2 && argv[1][0] == 'x' && !argv[1][1]) {
        static const uint8_t sample[] = "lapis-private";
        uint64_t base = (uintptr_t)arena.page;
        if (!init_private(&arena,sample,sizeof(sample)-1)) return 1;
        if (fwrite(&base,1,sizeof(base),stdout) != sizeof(base) ||
            fwrite(arena.stream,1,HOB_BYTES,stdout) != HOB_BYTES ||
            fwrite(arena.page,1,PAGE_BYTES,stdout) != PAGE_BYTES) return 1;
        if (!consume(&arena,sizeof(sample)-1)) return 1;
        return fwrite(arena.page,1,PAGE_BYTES,stdout) != PAGE_BYTES;
    }
    if (argc != 1) return 2;
    int rc = run(&arena);
    if (rc) {
        fprintf(stderr,"InfoBlk failure at line %d\n",rc);
        return 1;
    }
    puts("Private InfoBlk: lengths 1, 37, 2599; pointer rejection, HOB bounds, writebacks and guards PASS");
    return 0;
}
#endif
