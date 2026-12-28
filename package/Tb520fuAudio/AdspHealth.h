// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// TB710FU 863e5e7: slave-kernel bit 0 outranks a previously negotiated link.
// Like OnePlus Sm8750Adsp, notify clients on transport loss. There is no
// in-place DSP restart here: a later doorbell cannot revive the old FIFOs.
namespace lapis_adsp {
constexpr uint32_t kFatal = 1u << 0;
enum Health { Starting, Ready, Failed, Fatal, Broken };

inline bool failed(Health state) { return state == Failed || state == Fatal || state == Broken; }

inline Health observe(Health previous, uint32_t slave, bool started, bool negotiated, bool broken)
{
    if (failed(previous)) return previous;
    if (slave & kFatal) return Fatal;
    if (broken) return Broken;
    return started && negotiated ? Ready : Starting;
}
}
