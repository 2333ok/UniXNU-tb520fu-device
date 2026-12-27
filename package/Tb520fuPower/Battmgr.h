/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Read-only subset of UniXNU-tb710fu@4c507c1 Tb710fuBattmgr.c.
 * lapis live.dts: /soc/qcom,pmic_glink/qcom,battery_charger.
 * Only query the pack and USB input, never UCSI source supplies or wls_tx. */
#pragma once
#include <stdint.h>

enum { BmOwner = 32778, BmSubscribe = 4, BmNotification = 7,
       BmBatteryGet = 0x30, BmUsbGet = 0x32 };
enum { BmPresent, BmCapacity, BmStatus, BmUsbOnline, BmVoltage, BmCurrent, BmCounter, BmFull,
       BmTemperature, BmChargeType, BmCtrlLimit, BmCtrlMax, BmUsbType, BmUsbAdapter,
       BmUsbVoltage, BmUsbCurrent, BmUsbMax, BmUsbLimit, BmFields };
enum { BmIgnored, BmAnswer, BmCycleDone, BmNotified };

typedef struct {
    uint32_t value[BmFields];
    unsigned cursor, inFlight, pending, valid;
    uint32_t cycles, errors, timeouts;
} Battmgr;

typedef struct {
    unsigned percent;
    int external, charging, full, critical;
} BatterySample;

static inline void put32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static inline uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void bmSubscribe(uint8_t out[28])
{
    put32(out, BmOwner);
    put32(out + 4, 1);
    put32(out + 8, BmSubscribe);
    put32(out + 12, 0);
    put32(out + 16, 0);
    put32(out + 20, 1);
    put32(out + 24, 100);
}

/* Coalesce events during a cycle. Keep the completed sample until the next GET. */
/* TB710FU@4c507c1 Tb710fuBattmgr.c and its vendor property table.
 * New lapis fields are optional raw diagnostics only. Keep opcode and ID
 * together: e.g. property 7 is battery voltage or USB adapter type. */
static const struct { uint8_t opcode, id; } bmProperty[] = {
    {BmBatteryGet, 2}, {BmBatteryGet, 4}, {BmBatteryGet, 0}, {BmUsbGet, 0},
    {BmBatteryGet, 7}, {BmBatteryGet, 9}, {BmBatteryGet, 14}, {BmBatteryGet, 17},
    {BmBatteryGet, 12}, {BmBatteryGet, 3}, {BmBatteryGet, 10}, {BmBatteryGet, 11},
    {BmUsbGet, 6}, {BmUsbGet, 7}, {BmUsbGet, 1}, {BmUsbGet, 3},
    {BmUsbGet, 4}, {BmUsbGet, 5}
};

static inline int bmNext(Battmgr *b, uint8_t out[24])
{
    if (b->inFlight) return 0;
    if (!b->cursor) {
        if (!b->pending) return 0;
        b->pending = b->valid = 0;
    }
    put32(out, BmOwner);
    put32(out + 4, 1);
    put32(out + 8, bmProperty[b->cursor].opcode);
    put32(out + 12, 0);
    put32(out + 16, bmProperty[b->cursor].id);
    put32(out + 20, 0);
    b->inFlight = 1;
    return 1;
}

static inline int bmAdvance(Battmgr *b)
{
    b->inFlight = 0;
    if (++b->cursor < BmFields) return BmAnswer;
    b->cycles++;
    b->cursor = 0;
    return BmCycleDone;
}

static inline int bmTimeout(Battmgr *b)
{
    if (!b->inFlight) return BmIgnored;
    b->timeouts++;
    return bmAdvance(b);
}

static inline int bmReceive(Battmgr *b, const uint8_t *data, uint32_t length)
{
    if (length < 12 || le32(data) != BmOwner) return BmIgnored;
    const uint32_t op = le32(data + 8);
    if (op == BmNotification && length >= 16) {
        b->pending = 1;
        return BmNotified;
    }
    if (!b->inFlight || length < 24 || le32(data + 4) != 1) return BmIgnored;
    const unsigned i = b->cursor;
    if (op != bmProperty[i].opcode ||
        le32(data + 12) != bmProperty[i].id) return BmIgnored;
    if (le32(data + 20)) b->errors++;
    else {
        b->value[i] = le32(data + 16);
        b->valid |= 1u << i;
    }
    return bmAdvance(b);
}

/* Never report a failed read as an empty pack or combine different refreshes.
 * POWER_SUPPLY_STATUS and USB online are independent (charge hold, unplug).
 * Do not infer full from a rounded percentage or assume the sign of current. */
static inline int bmSample(const Battmgr *b, BatterySample *s)
{
    // All fields from BmVoltage onward are optional. A missing meter must not hide the pack.
    const unsigned required = (1u << BmVoltage) - 1;
    if ((b->valid & required) != required) return 0;
    const uint32_t status = b->value[BmStatus], capacity = b->value[BmCapacity];
    if (b->value[BmPresent] != 1 || capacity > 10000 || b->value[BmUsbOnline] > 1 ||
        status < 1 || status > 4) return 0;
    s->percent = (capacity + 50) / 100;
    s->external = b->value[BmUsbOnline] == 1;
    s->charging = s->external && status == 1;
    s->full = s->external && status == 4;
    s->critical = !s->external && s->percent <= 2;
    return 1;
}

/* Preserve the last complete sample while its replacement is in progress.
 * Invalidate as soon as a required reply fails. Optional fields remain
 * independent, and only a completed cycle can restore validity. */
enum { BmKeep, BmInvalidate, BmDropOptional, BmPublish };
static inline int bmTelemetry(const Battmgr *b, int result, int online, BatterySample *s)
{
    if (!online) return BmInvalidate;
    if (result == BmCycleDone) return bmSample(b, s) ? BmPublish : BmInvalidate;
    if (result != BmAnswer) return BmKeep;
    if (b->cursor <= BmVoltage) {
        const unsigned answered = (1u << b->cursor) - 1;
        if ((b->valid & answered) != answered ||
            (b->cursor == BmVoltage && !bmSample(b, s))) return BmInvalidate;
    } else if (!(b->valid & (1u << (b->cursor - 1)))) {
        return BmDropOptional;
    }
    return BmKeep;
}

/* Drop partially received replies across a channel generation. Counters
 * describe this boot, so a reconnect cannot conceal a failure. */
static inline void bmDisconnect(Battmgr *b)
{
    b->cursor = b->inFlight = b->pending = b->valid = 0;
}
