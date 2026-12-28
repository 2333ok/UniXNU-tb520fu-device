// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the patched production parser against a verified host simulation.
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/sha.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include "RootDiagnostics.h"
#include "SeedDisk.h"
#include "PersistOverlay.h"

static std::ifstream disk;
static UfsRootDiagnostics gRootDiagnostic;
constexpr unsigned kDataMax = 131072, kIOReturnSuccess = 0;
const char *gRootPartitionName = "macos";
const char *gDataPartitionName = "macos_data";
static int hostRead4k(uint8_t lun, uint64_t lba, uint32_t count, void *out) {
    assert(!lun && count <= kDataMax / 4096);
    disk.seekg(lba * 4096);
    return disk.read(static_cast<char *>(out), count * 4096) ? 0 : 1;
}
#include "RootLayout.h"

int main(int argc, char **argv) {
    assert(argc == 3);
    disk.open(argv[1], std::ios::binary);
    assert(disk);
    RootLayout layout{};
    const char *why = nullptr;
    assert(findRootLayout(&layout, &why));
    assert(layout.manifestStatus == 0 && layout.windows == 3 && layout.objects == 3);
    assert(layout.userdataLast < layout.dataFirst && layout.dataImageBytes == 0);
    std::ifstream seed(argv[2], std::ios::binary | std::ios::ate);
    assert(seed && seed.tellg() > 0 && seed.tellg() <= 256 * 1024 * 1024);
    std::vector<uint8_t> blob(seed.tellg());
    seed.seekg(0);
    assert(seed.read(reinterpret_cast<char *>(blob.data()), blob.size()));
    SeedDisk image;
    assert(ramPackedLayout(blob.data(), blob.size(), &image.bytes));
    assert(seedCountNonzero(blob.data(), blob.size(), &image.capacity));
    std::vector<uint64_t> indexes(image.capacity);
    std::vector<uint8_t *> pointers(image.capacity);
    std::vector<uint8_t> pages(image.capacity * 4096);
    struct Pool {
        uint8_t *next;
        uint8_t *allocate() { auto p = next; next += 4096; return p; }
    } pool{pages.data()};
    image.index = indexes.data();
    image.page = pointers.data();
    assert(seedImportSparse(image, blob.data(), blob.size(), pool));
    SHA256_CTX ctx;
    uint8_t hash[32], header[4096];
    seedIdentity(image, ctx, [](auto &c) { SHA256_Init(&c); },
                 [](auto &c, const void *p, size_t n) { SHA256_Update(&c, p, n); },
                 [](auto &c, uint8_t *h) { SHA256_Final(h, &c); }, hash);
    const auto count = image.bytes / 4096;
    const auto first = layout.dataLast + 1 - 262144 - persist::windowBlocks(count);
    assert(first >= layout.dataFirst + 1024 && first < layout.dataLast);
    assert(!hostRead4k(0, first, 1, header));
    uint64_t gen = 0;
    assert(!persist::checkHeader(header, count, hash, &gen) && gen == 1);
    hash[0] ^= 1;
    assert(persist::checkHeader(header, count, hash, nullptr) == 3);
    gDataPartitionName = "missing";
    RootLayout missing{};
    assert(!findRootLayout(&missing, &why));
    puts("NativeUfs split root, 3+3 windows/objects, SeedDisk and PersistOverlay OK");
}
