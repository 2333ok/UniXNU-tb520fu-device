// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <libfdt.h>
#include <stdio.h>
#include <stdlib.h>
#include "../firmware/dualboot/selector.c"

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long bytes = ftell(file);
    assert(bytes >= 40 && bytes <= STAGE0_FDT_MAX);
    unsigned char *live = malloc(bytes);
    rewind(file);
    assert(live && fread(live, 1, bytes, file) == (size_t)bytes);
    fclose(file);
    assert(!fdt_check_full(live, bytes));
    assert(!fdt_node_check_compatible(live, 0, "qcom,lapis"));
    assert(lapis_select(live, bytes, 1, VOLUME_UP, 1, 1) == MENU);
    assert(lapis_select(live, bytes, 1, 0, 1, 1) == ANDROID);
    assert(lapis_select(live, bytes, 1, VOLUME_DOWN, 1, 1) == ANDROID);
    assert(lapis_select(live, bytes, 1, 3, 1, 1) == ANDROID);
    assert(lapis_select(live, bytes, 0, VOLUME_UP, 1, 1) == ANDROID);
    assert(lapis_select(live, bytes, 1, VOLUME_UP, 0, 1) == STOP);
    assert(lapis_select(live, bytes, 1, VOLUME_UP, 1, 0) == ANDROID);
    assert(lapis_select(live, fdt_totalsize(live)-1, 1, VOLUME_UP, 1, 1) == ANDROID);
    free(live);

    unsigned char tree[2048] __attribute__((aligned(8)));
    assert(!fdt_create_empty_tree(tree, sizeof(tree)));
    int chosen = fdt_add_subnode(tree, 0, "chosen");
    assert(chosen >= 0);
    assert(lapis_select(tree, sizeof(tree), 1, 1, 1, 1) == ANDROID);
    const char *blocked[] = {
        "", "androidboot.mode=charger", "a=1\tandroidboot.mode=charging x",
        "androidboot.mode=recovery", "androidboot.force_normal_boot=0",
        "androidboot.mode=fastboot", "androidboot.mode=unknown", "androidboot.mode=normal androidboot.mode=normal",
        "androidboot.mode=normal androidboot.mode=recovery", "androidboot.mode=chargerX", "x\ny"
    };
    for (unsigned i = 0; i < sizeof(blocked)/sizeof(*blocked); ++i) {
        assert(!fdt_setprop_string(tree, chosen, "bootargs", blocked[i]));
        assert(lapis_select(tree, sizeof(tree), 1, 1, 1, 1) == ANDROID);
    }
    assert(!fdt_setprop_string(tree, chosen, "bootargs", "xandroidboot.mode=charger androidboot.mode=normal"));
    assert(lapis_select(tree, sizeof(tree), 1, 1, 1, 1) == MENU);
    assert(!fdt_setprop(tree, chosen, "bootargs", "bad", 3));
    assert(lapis_select(tree, sizeof(tree), 1, 1, 1, 1) == ANDROID);
    puts("Lapis FDT, routing, key combinations, invalid inputs and fallback passed");
}
