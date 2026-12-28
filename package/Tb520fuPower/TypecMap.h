// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only bus 0 metadata. See Linux spmi-pmic-arb.c (_pmic_arb_read_apid_map,
// pmic_arb_offset_v7) and OnePlus c5dee36f Sm8750SpmiObserver.h.
// Include after the board's SPMI accessors. No PMIC command or IRQ access.
#pragma once
#include "../../firmware/overlay/Platforms/Lenovo/tb520fuPkg/Drivers/Tb520fuKeyInputDxe/Tb520fuSpmiKeys.h"

namespace lapis_power {
// Linux pm8550b.dtsi: SID 7, port 0x2b00. Read access unverified on lapis.
constexpr unsigned typecPpid = 0x72b;

struct TypecMap {
    int layout;
    unsigned count, matches, local, writers, irqOwners;
    int first, last, localApid;

    const char *state() const {
        if (layout) return "invalid";
        if (!matches) return "absent";
        if (matches > 1) return "duplicate";
        return local ? "ee0" : "foreign";
    }
};

// Owner bits identify write EE, NOT observer read permission. Do not use
// sk_find_apid's first-match fallback as proof of access or select an APID.
inline TypecMap inspectTypecMap(const sk_arbiter &bus) {
    TypecMap m{};
    m.first = m.last = m.localApid = -1;
    m.layout = bus.ee == 0 ? sk_layout(&bus, &m.count) : 4;
    if (m.layout) return m;
    for (unsigned i = 0; i < m.count; ++i) {
        const uint32_t map = TB520FU_SPMI_READ32(bus.core + SK_APID_MAP / 4 + i);
        if (((map >> 8) & 0xfffu) != typecPpid) continue;
        const unsigned ee = TB520FU_SPMI_READ32(bus.cnfg + SK_CNFG_OWNER / 4 + i) & 7u;
        if (!m.matches++) m.first = (int)i;
        m.last = (int)i;
        m.writers |= 1u << ee;
        if (map & (1u << 24)) m.irqOwners |= 1u << ee;
        if (ee == bus.ee) {
            ++m.local;
            m.localApid = m.local == 1 ? (int)i : -1;
        }
    }
    return m;
}
} // namespace lapis_power
