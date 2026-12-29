#include "config.h"
#include <libfdt.h>

_Static_assert(sizeof(struct methods) == 0x138 &&
               offsetof(struct methods, find) == 0x30 &&
               offsetof(struct methods, group) == 0x58 &&
               offsetof(struct methods, words) == 0xa8 &&
               offsetof(struct methods, byte) == 0xc8, "B-126 slots");
_Static_assert(sizeof(struct config) == 0x1c &&
               offsetof(struct config, perf) == 5 &&
               offsetof(struct config, timeout) == 12 &&
               offsetof(struct config, fua) == 20 &&
               offsetof(struct config, retries) == 21, "UFS config");

// Caller supplies the validated tree. A unit-less name must be unambiguous.
static int find(struct node *out, const char *path)
{
    if (!out || !out->tree || !path || *path != '/') return -1;
    int parent = 0;
    while (*path) {
        const char *part = ++path;
        size_t n = strcspn(part, "/");
        if (!n) return -1;
        int child, match = -1;
        fdt_for_each_subnode(child, out->tree, parent) {
            const char *name = fdt_get_name(out->tree, child, NULL);
            if (!name) return -1;
            if (strncmp(name, part, n) || (name[n] && name[n] != '@')) continue;
            if (match >= 0) return -1;
            match = child;
        }
        if (match < 0 || child != -FDT_ERR_NOTFOUND) return -1;
        parent = match;
        path += n;
    }
    out->offset = parent;
    return 0;
}

static int byte(const struct node *n, const char *key, uint8_t *out)
{
    int len;
    const uint8_t *p = fdt_getprop(n->tree, n->offset, key, &len);
    if (!p || len != 1 || !out) return -1;
    *out = *p;
    return 0;
}

static int words(const struct node *n, const char *key, uint32_t *out, size_t cap)
{
    int len;
    const fdt32_t *p = fdt_getprop(n->tree, n->offset, key, &len);
    if (!out || !p || len != 8 || cap < 8) return -1;
    out[0] = fdt32_ld(p);
    out[1] = fdt32_ld(p + 1);
    return 0;
}

// Deliberately stricter than a generic format decoder. Match both field order
// and names so equal-width properties cannot silently change meaning.
static int group(const struct node *n, const char *format, void *out, size_t cap)
{
    static const char *const time[] = {"fDeviceInitTimeoutUs", "UTRDPollTimeoutUs"};
    static const char *const speed[] = {"EnableHighSpeed", "NumGears", "NumLanes", "Rate"};
    if (!format || !out) return -1;
    int ww = !strcmp(format, "ww");
    if (!ww && strcmp(format, "bbbb")) return -1;
    const char *const *keys = ww ? time : speed;
    unsigned count = ww ? 2 : 4, width = ww ? 4 : 1;
    if (cap < count * width) return -1;
    uint8_t buf[8];
    int prop;
    unsigned i = 0;
    fdt_for_each_property_offset(prop, n->tree, n->offset) {
        int len;
        const char *name;
        const void *p = fdt_getprop_by_offset(n->tree, prop, &name, &len);
        if (!p || i >= count || len != (int)width || strcmp(name, keys[i])) return -1;
        if (ww) {
            uint32_t value = fdt32_ld(p);
            memcpy(buf + i * width, &value, width);
        } else buf[i] = *(const uint8_t *)p;
        ++i;
    }
    if (i != count || prop != -FDT_ERR_NOTFOUND) return -1;
    memcpy(out, buf, count * width);
    return 0;
}

const struct methods local_dtb = {
    .version = 0x10002, .find = find, .group = group, .words = words, .byte = byte,
};

void defaults(struct consumer *c, unsigned platform)
{
    uint8_t gear = platform == 15 ? 1 : 5;
    *c = (struct consumer){.active = {
        .init = {1, gear, 2, 2}, .perf = {1, gear, 2, 2},
        .timeout = {2500000, 30000000}, .fua = 1, .retries = 5,
    }};
}

int load_config(struct consumer *c, const struct methods *ops, size_t table_bytes,
                const void *tree, size_t bytes, unsigned platform)
{
    if (c->ready) return CONFIG_OK;
    c->attempts++;
    c->calls = 0;
    c->attempt = c->active;
    if (!ops || table_bytes != sizeof *ops || ops->version != local_dtb.version ||
        ops->find != find || ops->group != group || ops->words != words ||
        ops->byte != byte || !tree || bytes < sizeof(struct fdt_header) ||
        fdt_check_full(tree, bytes) || fdt_totalsize(tree) != bytes)
        return READ_FAILED;

    struct config *v = &c->attempt;
    struct node n = {tree, 0};
    uint32_t reg[2];
#define READ(fn, ...) do { ++c->calls; if (ops->fn(__VA_ARGS__)) return READ_FAILED; } while (0)
#define ROOT "/soc/storage/ufs0"
    READ(find, &n, ROOT);
    READ(words, &n, "reg", reg, sizeof reg);
    if (reg[0] != 0x1d80000) return BAD_BASE;
    READ(byte, &n, "FUA_Value", &v->fua);
    READ(byte, &n, "LinkStartupRetryCount", &v->retries);
    READ(find, &n, ROOT "/timeout_values");
    READ(group, &n, "ww", v->timeout, sizeof v->timeout);
    READ(find, &n, ROOT "/init_speed_params");
    READ(group, &n, "bbbb", v->init, sizeof v->init);
    READ(find, &n, ROOT "/perf_speed_params");
    READ(group, &n, "bbbb", v->perf, sizeof v->perf);
#undef ROOT
#undef READ
    if (platform == 15) v->init[1] = v->perf[1] = 1;
    // Preserve evidence of partial writes but publish only complete reads.
    c->active = *v;
    c->ready = 1;
    return CONFIG_OK;
}
