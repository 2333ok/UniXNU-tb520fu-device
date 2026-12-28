// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../Tb520fuPower/QcomUcsi.h"

namespace tb520fu_otg {
enum OtgRole : int {
    kRoleDevice = 0,
    kRoleHost = 1,
    kRoleBlocked = 2,
};

// On lapis the stock charger also reports UFP (0x400b0800), but
// without the USB flag. Do not yield CDC or start xHCI for power alone.
// A transient change of flags must not tear down a live peripheral:
// keep the existing worker's disconnect and port-idle checks.
inline int requestedRole(int current, int connected, int usb, int partner)
{
    if (current == kRoleBlocked || !connected) return current;
    if (partner == kUcsiPartnerDfp) return kRoleDevice;
    if (usb && (partner == kUcsiPartnerUfp || partner == kUcsiPartnerCableUfp))
        return kRoleHost;
    return current;
}
} // namespace tb520fu_otg
