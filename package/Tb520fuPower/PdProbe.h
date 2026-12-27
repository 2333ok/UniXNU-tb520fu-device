// SPDX-License-Identifier: BSD-2-Clause-Patent
// ChargeContract.h copyright (c) 2026 Leo Zhang.
// Read-only partner source discovery. Protocol reference: OnePlus c5dee36f
// Sm8750Power/ChargeContract.h. Use lapis' existing single UCSI mailbox,
// framing, timeouts and change handler. Never request a power or role change.
#pragma once
#include "QcomUcsi.h"

namespace lapis_power {
struct PdSupply {
    enum Kind { Other, Fixed, Pps } kind;
    uint32_t minMv, maxMv, ma;

    static PdSupply parse(uint32_t p) {
        if ((p >> 30) == 0) {
            const uint32_t mv = ((p >> 10) & 1023) * 50;
            return {Fixed, mv, mv, (p & 1023) * 10};
        }
        if ((p >> 28) == 12)
            return {Pps, ((p >> 8) & 255) * 100, ((p >> 17) & 255) * 100, (p & 127) * 50};
        return {}; // preserve the raw object and its index
    }

    bool request(uint32_t rdo, uint32_t &mv, uint32_t &maOut) const {
        if (minMv < 3000 || maxMv > 21000 || minMv > maxMv || !ma || ma > 5000) return false;
        if (kind == Pps) {
            if (ma < 500 || rdo & ((1u << 27) | (3u << 21) | (3u << 7))) return false;
            mv = ((rdo >> 9) & 4095) * 20;
            maOut = (rdo & 127) * 50;
        } else if (kind == Fixed) {
            mv = maxMv;
            maOut = ((rdo >> 10) & 1023) * 10;
            const uint32_t bound = (rdo & 1023) * 10;
            if (maOut < 100 || bound < 100 || bound > ma || ((rdo & (1u << 27)) ? bound > maOut : bound < maOut)) return false;
        } else return false;
        return mv >= minMv && mv <= maxMv && maOut && maOut <= ma;
    }
};

// Independent clocks: a status response is not a voltage measurement.
struct PdEvents {
    uint32_t entry, rdo, uv;
    bool haveRdo, haveUv;
    void epoch(uint32_t e) {
        if (entry != e) { *this = {}; entry = e; }
    }
    bool status(uint32_t e, uint32_t value) {
        epoch(e);
        if (haveRdo && value == rdo) return false;
        haveRdo = true;
        rdo = value;
        return true;
    }
    bool voltage(uint32_t e, uint32_t value) {
        epoch(e);
        if (value > 50000000) { haveUv = false; return false; }
        if (haveUv && (value > uv ? value - uv : uv - value) < 100000) return false;
        haveUv = true;
        uv = value;
        return true;
    }
};

struct PdProbe {
    enum Step { Idle, Initial, Page0, Page4, Verify, Done };
    enum Result { Empty, Reading, NonPd, Unsupported, Rejected, Malformed, Changed, Complete };
    Step step, next;
    Result result;
    bool ack, cancelled;
    uint32_t entry, status, rdo, count, objects[7];
    uint64_t tick;

    static bool sink(uint32_t s) { return ((s >> 16) & 31u) == 11; }
    bool decoded(uint32_t &mv, uint32_t &ma) const {
        const unsigned pos = rdo >> 28;
        return step == Idle && !cancelled && result == Complete && pos && pos <= count &&
               PdSupply::parse(objects[pos-1]).request(rdo, mv, ma);
    }
    uint32_t issue(QcomUcsi &u, Step which, uint8_t *out) {
        step = which;
        ack = false;
        // Connector 1, partner (bit 23), offset, count minus one, source (bit 34).
        uint64_t cmd = kUcsiStatus;
        if (step == Page0 || step == Page4)
            cmd = 0x810010ull | (1ull << 34) |
                  (step == Page0 ? 3ull << 32 : (2ull << 32) | (4ull << 24));
        return ucsi_command(&u, kUcsiDiagnostic, out, cmd);
    }
    uint32_t begin(QcomUcsi &u, uint32_t epoch, uint8_t *out) {
        if (u.state != kUcsiReady || u.polling || u.change_pending ||
            (u.buffer_bytes != 48 && u.buffer_bytes != QCOM_UCSI_V2_BUFFER)) return 0;
        *this = {};
        result = Reading;
        entry = epoch;
        return issue(u, Initial, out);
    }
    void payload(const QcomUcsi &u, const uint8_t *p, unsigned size, uint64_t now) {
        next = Done;
        if (step == Initial || step == Verify) {
            if (size < 8 || size > (u.buffer_bytes == 48 ? 16u : 19u)) { result = Malformed; return; }
            const uint32_t s = ucsi_get32(p);
            const uint32_t r = ucsi_get32(p + 4);
            const bool changed = step == Verify && ((s >> 16) != (status >> 16) || r != rdo);
            status = s;
            rdo = r;
            tick = now;
            if (changed) result = Changed;
            else if (!sink(s)) result = NonPd;
            else if (step == Verify) result = Complete;
            else if (!(u.features & 16u)) result = Unsupported;
            else next = Page0;
            return;
        }
        if (size % 4 || size > (step == Page0 ? 16u : 12u) || (!size && step == Page0)) {
            result = Malformed;
            return;
        }
        for (unsigned i = 0; i < size; i += 4) {
            const uint32_t word = ucsi_get32(p + i);
            if (!word || count >= 7) { result = Malformed; return; }
            objects[count++] = word;
        }
        // The first source PDO must describe vSafe5V.
        const auto first = PdSupply::parse(objects[0]);
        if (first.kind != PdSupply::Fixed || first.maxMv != 5000 || !first.ma) {
            result = Malformed;
            return;
        }
        next = step == Page0 && count == 4 ? Page4 : Verify;
    }
    // Called only for a matched, transport-successful READ/WRITE response.
    // Finish the current command's ACK before handing a change to normal UCSI.
    uint32_t reply(QcomUcsi &u, const uint8_t *data, uint32_t size, uint32_t epoch,
                   uint64_t now, uint8_t *out) {
        if (u.state != kUcsiDiagnostic || size < 12) return 0;
        if (epoch != entry) cancelled = true;
        if (ucsi_get32(data + 8) == kUcsiOpWrite) return ucsi_read_request(out);
        if (size != u.buffer_bytes + 16 || (ucsi_get32(data + 12) & 0xffffu) != u.version) {
            u.state = kUcsiFailed;
            u.status_valid = 0;
            result = Malformed;
            return 0;
        }
        const uint32_t c = u.cci = ucsi_get32(data + 12 + kUcsiOffCci);
        if (c & kUcsiCciBusy) { u.polling = 1; return 0; }
        if (((c >> 1) & 127) == 1) u.change_pending = 1;
        if (ack) {
            if (!(c & kUcsiCciAckComplete)) { u.polling = 1; return 0; }
            if (cancelled || u.change_pending) result = Changed;
            else if (c & (kUcsiCciError | kUcsiCciNotSupported)) result = Rejected;
            else if (next != Done) return issue(u, next, out);
            step = Idle;
            u.state = kUcsiReady;
            if (u.change_pending) {
                u.change_pending = 0;
                u.change_read = 1;
                return ucsi_command(&u, kUcsiAskStatus, out, kUcsiStatus);
            }
            return 0;
        }
        if (!(c & kUcsiCciCommandComplete)) { u.polling = 1; return 0; }
        next = Done;
        if (c & (kUcsiCciNotSupported | kUcsiCciError)) result = Rejected;
        else if (!cancelled && !u.change_pending)
            payload(u, data + 12 + kUcsiOffMessageIn, (c >> 8) & 255u, now);
        ack = true;
        return ucsi_command(&u, kUcsiDiagnostic, out, kUcsiAckCommand);
    }
};
} // namespace lapis_power
