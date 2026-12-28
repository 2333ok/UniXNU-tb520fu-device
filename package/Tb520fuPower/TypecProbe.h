// SPDX-License-Identifier: BSD-2-Clause-Patent
// Awake-only PM8550B diagnostic. Linux pm8550b.dtsi, qcom_pmic_typec_port.c
// and spmi-pmic-arb.c (v7). No IRQ, configuration or power policy changes.
#pragma once
#include "TypecMap.h"

namespace lapis_power {
inline const char *typecLevel(unsigned raw) {
    // Water, VBUS error, reserved bit or an incomplete CC transition.
    if (raw & 0x94) return "unknown";
    if (!(raw & 0x61)) return "detached";
    if (!(raw & 1) || !(raw & 8)) return "unknown";
    if (raw & 0x40) return "source";
    return raw & 0x20 ? "sink-vbus" : "unknown";
}

struct TypecProbe {
    unsigned samples = 0, status = 0, raw = 0;
    const char *result = "untested";
    bool stopped = false;

    // Require the B-088 topology, rediscover APIDs instead of fixing addresses.
    // Only the keys worker can issue a transaction; never call from standby.
    void sample(const sk_arbiter &bus, const TypecMap &m) {
        if (stopped) return;
        stopped = true;
        result = "mapping";
        raw = status = 0;
        unsigned count = 0;
        if (bus.ee || m.layout || sk_layout(&bus, &count) || count != m.count ||
            m.matches != 2 || m.local != 1 || m.localApid != m.last ||
            m.first < 0 || m.first >= m.last || (unsigned)m.last >= count ||
            m.writers != 9 || m.irqOwners != 8) return;
        const auto matches = [&](int i, unsigned owner, bool irq) {
            const unsigned map = TB520FU_SPMI_READ32(bus.core + SK_APID_MAP / 4 + i);
            return ((map >> 8) & 0xfff) == typecPpid && !!(map & (1u << 24)) == irq &&
                (TB520FU_SPMI_READ32(bus.cnfg + SK_CNFG_OWNER / 4 + i) & 7) == owner;
        };
        if (!matches(m.first, 3, true) || !matches(m.last, 0, false)) return;

        // One EXT_READL byte at TYPEC_MISC_STATUS. Bound the work and retain
        // the raw transaction status, unlike sk_read8's combined error code.
        auto *ch = bus.obs + SK_OBS_APID_STRIDE * (unsigned)m.localApid / 4;
        ++samples;
        TB520FU_SPMI_WRITE32(ch + SK_CMD / 4, (SK_OP_EXT_READL << 27) | (0x0bu << 4));
        TB520FU_SPMI_BARRIER();
        result = "timeout";
        for (unsigned n = 0; n < 256; ++n) {
            status = TB520FU_SPMI_READ32(ch + SK_STATUS / 4);
            if (!(status & SK_STATUS_DONE)) continue;
            if (status != SK_STATUS_DONE) {
                result = status == (SK_STATUS_DONE | 4u) ? "denied" : "error";
                return;
            }
            TB520FU_SPMI_BARRIER();
            raw = TB520FU_SPMI_READ32(ch + SK_RDATA0 / 4) & 0xff;
            result = "ok";
            stopped = samples >= 300;
            return;
        }
    }
    const char *level() const {
        return status == SK_STATUS_DONE && samples ? typecLevel(raw) : "unknown";
    }
};
} // namespace lapis_power
