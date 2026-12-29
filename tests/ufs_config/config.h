#pragma once
#include <stddef.h>
#include <stdint.h>

// Local signatures for the four observed slots, not a firmware protocol.
struct node { const void *tree; int offset; };
struct methods {
    uint64_t version, reserved1[5];
    int (*find)(struct node *, const char *);
    uint64_t reserved2[4];
    int (*group)(const struct node *, const char *, void *, size_t);
    uint64_t reserved3[9];
    int (*words)(const struct node *, const char *, uint32_t *, size_t);
    uint64_t reserved4[3];
    int (*byte)(const struct node *, const char *, uint8_t *);
    uint64_t reserved5[13];
};
extern const struct methods local_dtb;

struct config {
    uint8_t init[5], perf[5], pad[2];
    uint32_t timeout[2];
    uint8_t fua, retries, reserved[6];
};
struct consumer {
    struct config active, attempt;
    unsigned ready, calls, attempts;
};
enum { CONFIG_OK = 0, BAD_BASE = 2, READ_FAILED = 5 };
void defaults(struct consumer *c, unsigned platform);
int load_config(struct consumer *c, const struct methods *ops, size_t table_bytes,
                const void *tree, size_t bytes, unsigned platform);
