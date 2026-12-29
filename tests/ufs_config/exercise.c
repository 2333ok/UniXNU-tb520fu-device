#include "config.h"
#include "power.h"
#include <assert.h>
#include <stdio.h>
#include <libfdt.h>

#ifdef NDEBUG
#error "Tests require assertions"
#endif

_Noreturn void stop_case(enum fault reason)
{
    fprintf(stderr, "unexpected simulator fault %d\n", reason);
    abort();
}

#define ROOT "/soc/storage/ufs0@1D80000"
static const struct config expected = {
    .init = {1,5,2,2}, .perf = {1,5,2,2}, .timeout = {2500000,30000000},
    .fua = 1, .retries = 5,
};
static const struct methods *ops = &local_dtb;
static int load(struct consumer *c, const void *tree)
{
    return load_config(c, ops, sizeof *ops, tree, fdt_totalsize(tree), 0);
}

static void stock(const void *tree, size_t bytes)
{
    struct consumer c;
    defaults(&c, 0);
    assert(!memcmp(&c.active, &expected, sizeof expected));
    // Poison every expected output so fallback defaults cannot pass as reads.
    memset(&c.active, 0, sizeof c.active);
    assert(load_config(&c, ops, sizeof *ops, tree, bytes, 0) == CONFIG_OK);
    assert(c.ready && c.calls == 10 && c.attempts == 1);
    assert(!memcmp(&c.active, &expected, sizeof expected));
    assert(load_config(&c, NULL, 0, NULL, 0, 0) == CONFIG_OK && c.attempts == 1);
    defaults(&c, 15);
    assert(c.active.init[1] == 1 && c.active.perf[1] == 1);
    assert(!load_config(&c, ops, sizeof *ops, tree, bytes, 15));
    assert(c.active.init[1] == 1 && c.active.perf[1] == 1);
    puts("stock config / 10 calls / cached / platform 15 OK");
}

static void boundaries(const void *tree, size_t bytes)
{
    struct consumer c;
    defaults(&c, 0);
    assert(load_config(&c, NULL, 0, tree, bytes, 0) == READ_FAILED);
    assert(load_config(&c, ops, sizeof *ops - 1, tree, bytes, 0) == READ_FAILED);
    assert(load_config(&c, ops, sizeof *ops, tree, bytes - 1, 0) == READ_FAILED);
    struct methods bad = *ops;
    bad.version++;
    assert(load_config(&c, &bad, sizeof bad, tree, bytes, 0) == READ_FAILED);
#define MISSING(slot) do { bad = *ops; bad.slot = NULL; \
    assert(load_config(&c, &bad, sizeof bad, tree, bytes, 0) == READ_FAILED); } while (0)
    MISSING(find);
    MISSING(byte);
    MISSING(group);
    MISSING(words);
#undef MISSING
    assert(!c.ready && !c.calls && !load(&c, tree));
    struct node n = {tree, 0};
    assert(!ops->find(&n, ROOT));
    uint32_t reg[2] = {9, 9};
    assert(ops->words(&n, "reg", reg, 7) && reg[0] == 9 && reg[1] == 9);
    assert(!ops->words(&n, "reg", reg, 8) && reg[0] == 0x1d80000 && reg[1] == 0x7000);
    uint8_t buf[5] = {9,9,9,9,9};
    assert(ops->byte(&n, "reg", buf) && buf[0] == 9);
    assert(!ops->find(&n, ROOT "/init_speed_params"));
    assert(ops->group(&n, "bbbb", buf, 3) && buf[0] == 9);
    assert(ops->group(&n, "ww", buf, sizeof buf));
    assert(!ops->group(&n, "bbbb", buf, sizeof buf) && buf[4] == 9);
    assert(!memcmp(buf, expected.init, 4));
    puts("protocol / truncation / output bounds OK");
}

static void retry(const void *tree, size_t bytes)
{
    // Mutations are confined to an expanded heap copy.
    int size = (int)bytes + 1024;
    void *tmp = malloc(size);
    assert(tmp);
    struct consumer c;
    defaults(&c, 0);
    assert(!fdt_open_into(tree, tmp, size));
    int root = fdt_path_offset(tmp, ROOT);
    assert(root >= 0);
    assert(fdt_add_subnode(tmp, fdt_parent_offset(tmp, root), "ufs0@0") >= 0);
    assert(load(&c, tmp) == READ_FAILED && c.calls == 1);
    assert(!fdt_open_into(tree, tmp, size));
    fdt32_t reg[] = {cpu_to_fdt32(0x12340000), cpu_to_fdt32(0x7000)};
    assert(!fdt_setprop(tmp, root, "reg", reg, sizeof reg));
    assert(load(&c, tmp) == BAD_BASE && c.calls == 2);
    assert(!fdt_open_into(tree, tmp, size));
    assert(!fdt_setprop_u32(tmp, root, "FUA_Value", 1));
    assert(load(&c, tmp) == READ_FAILED && c.calls == 3);
    assert(!fdt_open_into(tree, tmp, size));
    uint8_t zero = 0;
    assert(!fdt_setprop(tmp, root, "FUA_Value", &zero, 1));
    assert(!fdt_delprop(tmp, root, "LinkStartupRetryCount"));
    assert(load(&c, tmp) == READ_FAILED && c.calls == 4);
    assert(!c.attempt.fua && c.active.fua == 1);
    assert(!fdt_open_into(tree, tmp, size));
    int node = fdt_path_offset(tmp, ROOT "/timeout_values");
    assert(!fdt_delprop(tmp, node, "UTRDPollTimeoutUs"));
    assert(!fdt_setprop_u32(tmp, node, "UTRDPollTimeoutUs", 30000000));
    assert(load(&c, tmp) == READ_FAILED && c.calls == 6);
    assert(!fdt_open_into(tree, tmp, size));
    node = fdt_path_offset(tmp, ROOT "/perf_speed_params");
    assert(!fdt_delprop(tmp, node, "Rate"));
    assert(load(&c, tmp) == READ_FAILED && c.calls == 10);
    static const char *const paths[] = {
        ROOT "/timeout_values", ROOT "/init_speed_params", ROOT "/perf_speed_params"
    };
    for (unsigned i = 0; i < 3; ++i) {
        assert(!fdt_open_into(tree, tmp, size));
        assert(!fdt_del_node(tmp, fdt_path_offset(tmp, paths[i])));
        assert(load(&c, tmp) == READ_FAILED && c.calls == 5 + 2*i);
    }
    assert(!fdt_open_into(tree, tmp, size));
    node = fdt_path_offset(tmp, paths[1]);
    assert(!fdt_delprop(tmp, node, "NumGears"));
    assert(load(&c, tmp) == READ_FAILED && c.calls == 8);
    assert(!c.ready && !memcmp(&c.active, &expected, sizeof expected));
    assert(!load(&c, tree) && c.ready && c.calls == 10 && c.attempts == 11);
    assert(!memcmp(&c.active, &expected, sizeof expected));
    free(tmp);
    puts("failure at each of calls 1..10 / partial write isolation / retry OK");
}

static void notifications(void)
{
    struct device a = {0}, b = {0};
    const EFI_KERNEL_PROTOCOL *k = power_model(0);
    assert(attach(&a, k) == EFI_UNSUPPORTED && a.live && !a.registered);
    assert(deliver(DevicePwrON) == EFI_NOT_FOUND && !a.events);
    assert(!detach(&a) && !a.live);
    k = power_model(1);
    MpCpuIntf *mp = k->MpCpu;
    REGISTER_PWR_TRANSITION_NOTIFY saved = mp->RegisterPwrTransitionNotify;
    mp->RegisterPwrTransitionNotify = NULL;
    assert(attach(&a, k) == EFI_INVALID_PARAMETER && !a.live);
    mp->RegisterPwrTransitionNotify = saved;
    LockHandle *alias;
    assert(!k->Lock->InitLock("UFS_DRVR", &alias));
    assert(attach(&a, k) == EFI_INVALID_PARAMETER && !a.live);
    k->Lock->DestroyLock(alias);
    assert(!attach(&a, k) && a.live && a.registered);
    assert(!power_model(1) && attach(&b, k) == EFI_ALREADY_STARTED);
    assert(detach(&b) == EFI_NOT_FOUND);
    assert(!k->Lock->InitRecursiveLock("UFS_DRVR", &alias));
    assert(deliver(DevicePwrNone) == EFI_INVALID_PARAMETER && !a.events);
    k->Lock->AcquireLock(alias);
    assert(!deliver(DevicePwrOFF) && a.last == DevicePwrOFF && a.events == 1);
    k->Lock->ReleaseLock(alias);
    actor(2);
    assert(!begin_event(DevicePwrON));
    assert(detach(&a) == EFI_NOT_READY && a.live && a.registered);
    assert(deliver(DevicePwrOFF) == EFI_NOT_READY && a.events == 1);
    assert(!finish_event() && a.last == DevicePwrON && a.events == 2);
    assert(finish_event() == EFI_NOT_READY);
    k->Lock->DestroyLock(alias);
    UNREGISTER_PWR_TRANSITION_NOTIFY remove_fn = mp->UnRegisterPwrTransitionNotify;
    mp->UnRegisterPwrTransitionNotify = NULL;
    assert(detach(&a) == EFI_INVALID_PARAMETER && a.live && a.registered);
    mp->UnRegisterPwrTransitionNotify = remove_fn;
    assert(!detach(&a) && !a.live && !a.lock && !a.registered);
    assert(deliver(DevicePwrON) == EFI_NOT_FOUND && detach(&a) == EFI_NOT_FOUND);
    assert(!attach(&b, k) && !deliver(DevicePwrOFF));
    assert(b.events == 1 && a.events == 2);
    assert(!detach(&b));
    puts("UFS_DRVR / denied / missing slot / recursive callback / in-flight teardown / unregister failure / rebind OK");
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    for (int i = 1; i < argc; ++i) {
        FILE *f = fopen(argv[i], "rb");
        assert(f && !fseek(f, 0, SEEK_END));
        long bytes = ftell(f);
        assert(bytes > 0 && bytes <= 1024 * 1024);
        rewind(f);
        void *tree = malloc(bytes);
        assert(tree && fread(tree, 1, bytes, f) == (size_t)bytes && !fclose(f));
        printf("%s (%ld bytes)\n", argv[i], bytes);
        stock(tree, bytes);
        boundaries(tree, bytes);
        retry(tree, bytes);
        free(tree);
    }
    notifications();
    return 0;
}
