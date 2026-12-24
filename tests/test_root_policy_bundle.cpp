#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "../package/Tb520fuSourceStorage/RootPolicyBundle.h"

static void put64(std::vector<uint8_t> &buf, size_t off, uint64_t val)
{
    for (unsigned i = 0; i < 8; ++i) buf[off + i] = static_cast<uint8_t>((val >> (i * 8)) & 0xFFu);
}

static bool accept_all(const uint8_t *, size_t, bool, void *ctx)
{
    ++(*static_cast<unsigned *>(ctx));
    return true;
}

static bool reject_second(const uint8_t *, size_t, bool, void *ctx)
{
    unsigned *calls = static_cast<unsigned *>(ctx);
    return (++(*calls)) != 2;
}

int main()
{
    const size_t hdr = tb520fu::kRootPolicySignedHeaderBytes;
    const size_t count = 3;
    const size_t table_end = 32 + count * 16;
    const size_t total = table_end + count * hdr;
    std::vector<uint8_t> bundle(total, 0xA5);
    memcpy(bundle.data(), "VROOTB01", 8);
    put64(bundle, 8, 1);
    put64(bundle, 16, count);
    put64(bundle, 24, total);
    for (size_t i = 0; i < count; ++i) {
        put64(bundle, 32 + i * 16, table_end + i * hdr);
        put64(bundle, 40 + i * 16, hdr);
    }

    tb520fu::RootPolicyBundle out = {};
    unsigned calls = 0;
    assert(tb520fu::openRootPolicyBundle(bundle.data(), bundle.size(), accept_all, &calls, &out));
    assert(calls == count && out.count == count);

    /* Reject when any policy fails authentication and clear output */
    calls = 0;
    assert(!tb520fu::openRootPolicyBundle(bundle.data(), bundle.size(), reject_second, &calls, &out));
    assert(out.count == 0);

    /* Reject bad magic and unaligned handoff range */
    bundle[0] = 'X';
    assert(!tb520fu::openRootPolicyBundle(bundle.data(), bundle.size(), accept_all, &calls, &out));
    assert(!tb520fu::rootPolicyHandoffRange(0x1001, 4096));
    assert(tb520fu::rootPolicyHandoffRange(0x1000, 4096));

    puts("PASS: Tb520fuRootPolicyBundle (valid, auth-fail clear, bad magic, alignment)");
    return 0;
}
