// SPDX-License-Identifier: BSD-2-Clause-Patent
// B-128 fixture audit. Linux user space only; no MMIO or protocol publication.
#include <assert.h>
#include <libfdt.h>
#include <stdio.h>

#define IORT "/soc/iort"
#define APPS IORT "/APPS_MMU500_SMMU_APP"
#define UFS IORT "/NAMEDNODE_UFS_95MEM"
#define MAP UFS "/SIDMappings/SIDMappings_0"
#define HOST "/soc/ufshc@1d84000"
#define SMMU "/soc/apps-smmu@15000000"
#define SID 0x60

static const fdt32_t *cells(const void *f, int node, const char *key, int count)
{
    int n;
    const fdt32_t *p = fdt_getprop(f, node, key, &n);
    return p && n == count * 4 ? p : NULL;
}

static uint32_t one(const void *f, int node, const char *key)
{
    const fdt32_t *p = cells(f, node, key, 1);
    return p ? fdt32_ld(p) : UINT32_MAX;
}

static int exact(const void *f, int node, const char *key, const char *value)
{
    int n;
    const char *p = fdt_getprop(f, node, key, &n);
    return p && (size_t)n == strlen(value) + 1 && !memcmp(p, value, n);
}

static int listing;

static void emit(const void *f, int node, const char *source, unsigned id, unsigned mask)
{
    if (!listing) return;
    char path[512];
    assert(!fdt_get_path(f, node, path, sizeof(path)));
    printf("%s %x %x %s\n", source, id, mask, path);
}

static int iort(const void *f, size_t size)
{
    if (size < sizeof(struct fdt_header) || fdt_check_full(f, size) ||
        fdt_totalsize(f) != size) return 0;
    int root = fdt_path_offset(f, IORT), apps = fdt_path_offset(f, APPS);
    int ufs = fdt_path_offset(f, UFS), storage = fdt_path_offset(f, "/soc/storage/ufs0");
    if (root < 0 || apps < 0 || ufs < 0 || storage < 0) return 0;
    const fdt32_t *reg = cells(f, storage, "reg", 2);
    if (!reg || fdt32_ld(reg) != 0x1d80000 || fdt32_ld(reg+1) != 0x7000 ||
        one(f, root, "Signature") != 0x54524f49 ||
        one(f, apps, "BaseAddress") != 0x15000000 || one(f, apps, "Span") != 0x80000 ||
        one(f, apps, "phandle") != 1 || one(f, ufs, "DeviceMemAddressSize") != 36 ||
        one(f, ufs, "CacheCoherency") != 0 || !exact(f, ufs, "DevObjectName", "UFS_MEM"))
        return 0;
    unsigned nodes = 0, maps = 0, routes = 0, matches = 0;
    int client;
    fdt_for_each_subnode(client, f, root) {
        ++nodes;
        if (one(f, client, "Type") == 3) {
            if (one(f, client, "NumberofMappings") ||
                fdt_node_offset_by_phandle(f, fdt_get_phandle(f, client)) != client)
                return 0;
            continue;
        }
        int list = fdt_subnode_offset(f, client, "SIDMappings");
        if (list < 0 || one(f, client, "Type") != 1 ||
            (client != ufs && exact(f, client, "DevObjectName", "UFS_MEM"))) return 0;
        int m;
        unsigned count = 0;
        fdt_for_each_subnode(m, f, list) {
            ++count;
            ++maps;
            uint32_t ref = one(f, m, "OutputReference"), out = one(f, m, "OutputBase");
            int target = fdt_node_offset_by_phandle(f, ref);
            if (target < 0 || fdt_parent_offset(f, target) != root ||
                one(f, target, "Type") != 3 || one(f, m, "NumIDs") != 1 ||
                out == UINT32_MAX) return 0;
            if (target != apps) continue;
            ++routes;
            emit(f, client, "XBL", out & 65535, out >> 16);
            // Also reject another entry that could alias SID under a high-half mask.
            if (((out ^ SID) & 0xffff & ~(out >> 16)) == 0) {
                if (client != ufs || out != SID || ++matches != 1 ||
                    one(f, m, "InputBase") != 0x03000000 || one(f, m, "Flags")) return 0;
            }
        }
        if (m != -FDT_ERR_NOTFOUND || count != one(f, client, "NumberofMappings") ||
            (client == ufs && count != 1)) return 0;
    }
    return client == -FDT_ERR_NOTFOUND && nodes == 26 &&
           nodes == one(f, root, "NumberofIORTNodes") &&
           maps == 118 && routes == 110 && matches == 1;
}

static int android(const void *f, size_t length)
{
    if (length < sizeof(struct fdt_header) || fdt_check_full(f, length)) return 0;
    int apps = fdt_path_offset(f, SMMU), host = fdt_path_offset(f, HOST);
    if (apps < 0 || host < 0 || one(f, apps, "#iommu-cells") != 2) return 0;
    const fdt32_t *r = cells(f, host, "reg", 10);
    const fdt32_t *base = cells(f, apps, "reg", 4);
    if (!base || fdt32_ld(base) != 0x15000000 || !r || fdt32_ld(r) != 0x1d84000 ||
        fdt32_ld(r+1) != 0x3000 || fdt32_ld(r+2) != 0x1d88000) return 0;
    unsigned direct = 0, matches = 0, ranges = 0;
    int node = -1;
    while ((node = fdt_next_node(f, node, NULL)) >= 0) {
        int bytes;
        const fdt32_t *p = fdt_getprop(f, node, "iommus", &bytes);
        if (p && bytes % 4) return 0;
        for (int i = 0; p && i < bytes/4;) {
            int provider = fdt_node_offset_by_phandle(f, fdt32_ld(p+i++));
            if (provider < 0) return 0;
            uint32_t count = one(f, provider, "#iommu-cells");
            if (count > (unsigned)(bytes/4 - i)) return 0;
            if (provider == apps) {
                ++direct;
                uint32_t sid = fdt32_ld(p+i), mask = fdt32_ld(p+i+1);
                emit(f, node, "Android", sid, mask);
                if (!((sid ^ SID) & ~mask) &&
                    (node != host || mask || ++matches != 1)) return 0;
            }
            i += count;
        }
        p = fdt_getprop(f, node, "iommu-map", &bytes);
        if (p && bytes % 16) return 0;
        for (int i = 0; p && i < bytes/4; i += 4) {
            uint32_t start = fdt32_ld(p+i+2), count = fdt32_ld(p+i+3);
            if (fdt_node_offset_by_phandle(f, fdt32_ld(p+i+1)) != apps ||
                !count || count - 1 > UINT32_MAX - start ||
                (SID >= start && SID - start < count)) return 0;
            if (listing && count != 1) return 0;
            emit(f, node, "PCI", start, 0);
            ++ranges;
        }
    }
    return node == -FDT_ERR_NOTFOUND && direct == 89 && matches == 1 && ranges == 4;
}

struct sample { void *data; size_t size; };

static struct sample read_sample(const char *name)
{
    FILE *f = fopen(name, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long size = ftell(f);
    assert(size > 0 && size < 2*1024*1024);
    rewind(f);
    void *data = malloc(size);
    assert(data && fread(data, 1, size, f) == (size_t)size && !fclose(f));
    return (struct sample){data, size};
}

static const void *select_tree(const struct sample *samples, unsigned count)
{
    const void *found = NULL;
    for (unsigned i = 0; i < count; ++i) {
        if (!iort(samples[i].data, samples[i].size)) continue;
        if (found) return NULL;
        found = samples[i].data;
    }
    return found;
}

static void change(void *data, const char *path, const char *key, unsigned index, uint32_t v)
{
    int node = fdt_path_offset(data, path), len;
    const fdt32_t *p = fdt_getprop(data, node, key, &len);
    assert(node >= 0 && p && len >= 4 && index < (unsigned)len/4);
    fdt32_t word = cpu_to_fdt32(v);
    assert(!fdt_setprop_inplace_namelen_partial(data, node, key, strlen(key),
                                                index*4, &word, sizeof word));
}

int main(int argc, char **argv)
{
    listing = argc == 4 && !strcmp(argv[1], "--catalog");
    if (listing) {
        struct sample x = read_sample(argv[2]), d = read_sample(argv[3]);
        assert(iort(x.data, x.size) && android(d.data, d.size));
        free(x.data);
        free(d.data);
        return fflush(stdout)!=0;
    }
    assert(argc == 4);
    struct sample a = read_sample(argv[1]), b = read_sample(argv[2]), l = read_sample(argv[3]);
    assert(!select_tree(&a, 1));
    assert(select_tree((struct sample[]){a,b}, 2) == b.data);
    assert(select_tree((struct sample[]){b,a}, 2) == b.data);
    assert(!select_tree((struct sample[]){b,b}, 2));
    assert(!iort(b.data, b.size-1));
    puts("IORT unique tree: 26 nodes, 118 mappings, 110 apps, UFS_MEM SID 0x60");
    const struct { const char *path, *key; uint32_t value; } changes[] = {
        {MAP,"OutputBase",0x61}, {MAP,"OutputReference",2}, {MAP,"NumIDs",2},
        {MAP,"InputBase",0}, {MAP,"Flags",1}, {UFS,"CacheCoherency",1},
        {UFS,"NumberofMappings",0}, {APPS,"BaseAddress",0}, {APPS,"Span",0x200000},
        {IORT "/NAMEDNODE_CRYPTO/SIDMappings/SIDMappings_1","OutputBase",SID},
        {IORT "/NAMEDNODE_CRYPTO/SIDMappings/SIDMappings_1","OutputBase",0x100070},
    };
    void *copy = malloc(b.size);
    assert(copy);
    for (size_t i = 0; i < sizeof changes/sizeof *changes; ++i) {
        memcpy(copy, b.data, b.size);
        change(copy, changes[i].path, changes[i].key, 0, changes[i].value);
        assert(!iort(copy, b.size));
    }
    free(copy);
    assert(android(l.data, l.size));
    puts("Android: 89 direct apps references, 4 PCI ranges, unique UFS match");
    change(l.data, HOST, "iommus", 2, 1);
    assert(!android(l.data, l.size));
    change(l.data, HOST, "iommus", 2, 0);
    assert(android(l.data, l.size));
    change(l.data, "/soc/qcom,pcie@1c00000", "iommu-map", 2, SID);
    assert(!android(l.data, l.size));
    puts("IORT/Android negative cases PASS; live DMA ownership UNKNOWN");
    free(a.data);
    free(b.data);
    free(l.data);
    return 0;
}
