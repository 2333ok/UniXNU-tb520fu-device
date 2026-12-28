// SPDX-License-Identifier: BSD-2-Clause-Patent
// Swap luminance conversion adapted from UniXNU-tb710fu@4c507c1
// Tb710fuBacklightCore.c. The 500 nit SDR scale is logical, not calibrated.
#pragma once
#include "../Tb520fuBacklightSpec.h"

namespace lapis_bl {
constexpr unsigned maxNits = 500, minimum = 32, maximum = TB520FU_KTZ8866_DAC_MAX;

// Positive binary64 nits to 16.16 without kernel FP. Zero means no update.
inline unsigned swapLevel(uint64_t bits)
{
    unsigned exp = (bits >> 52) & 2047;
    if (!bits || bits >> 63 || exp == 2047) return 0;
    if (exp < 1023) return minimum;
    if (exp >= 1032) return maximum;
    constexpr uint64_t one = 1ull << 52, scale = maxNits << 16;
    uint64_t fixed = (one | (bits & (one - 1))) >> (1059 - exp);
    unsigned level = (fixed * maximum + scale / 2) / scale;
    if (level < minimum) return minimum;
    return level > maximum ? maximum : level;
}

struct Dac {
    uint8_t lo, hi;
    unsigned level() const { return tb520fu_ktz8866_decode_level(lo, hi); }
};

enum class Result { ok, unavailable, reverted, uncertain };

template<class Bus>
Result apply(Bus (&bus)[2], unsigned target, unsigned &actual, bool transition=false)
{
    Dac old[2];
    if (!bus[0].read(old[0]) || !bus[1].read(old[1]) ||
        (!transition && !old[0].level()) || old[0].level() != old[1].level()) return Result::unavailable;
    actual = old[0].level();
    if ((!transition && !target) || target == actual) return Result::ok;
    Dac next[2];
    for (unsigned i = 0; i < 2; ++i) {
        tb520fu_ktz8866_encode_level(target, &next[i].lo, &next[i].hi);
        next[i].lo |= old[i].lo & 0xf8;
    }
    if (bus[0].setVerified(next[0]) && bus[1].setVerified(next[1])) {
        actual = target;
        return Result::ok;
    }
    bool first = bus[0].setVerified(old[0]);
    bool second = bus[1].setVerified(old[1]);
    return first && second ? Result::reverted : Result::uncertain;
}
}
