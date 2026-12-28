// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for TB520FU USB-C OTG: QcomUcsi PPM handshake/role detection + PS5169 redriver.
#include "../package/Tb520fuOtg/Tb520fuPs5169.h"
#include "../package/Tb520fuOtg/Tb520fuOtgRole.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_ps5169()
{
    uint8_t regs[256] = {};
    auto rd = [&](uint8_t reg, uint8_t &val) -> bool {
        val = regs[reg];
        return true;
    };
    auto wr = [&](uint8_t reg, uint8_t val) -> bool {
        regs[reg] = val;
        return true;
    };
    unsigned delays = 0;
    auto delayMs = [&](unsigned ms) { delays += ms; };

    /* Wrong chip ID rejected */
    uint16_t id = 0;
    assert(!tb520fu_ps5169::detect(rd, &id));

    /* Exact PS5169 chip ID 0x6987 accepted */
    regs[0xac] = 0x87u;
    regs[0xad] = 0x69u;
    assert(tb520fu_ps5169::detect(rd, &id) && id == 0x6987u);

    /* Configure writes soft reset + 10ms delay + init table */
    assert(tb520fu_ps5169::configure(wr, delayMs));
    assert(delays == 10u);
    assert(regs[0x9d] == 0x00u && regs[0x40] == 0x80u && regs[0x78] == 0x7cu);

    /* USB 3.2 normal vs reverse orientation */
    assert(tb520fu_ps5169::setUsb3(wr, false));
    assert(regs[0x40] == 0xc0u && regs[0x8d] == 0x01u && regs[0x90] == 0x01u);
    assert(tb520fu_ps5169::setUsb3(wr, true));
    assert(regs[0x40] == 0xd0u && regs[0x8d] == 0x01u && regs[0x90] == 0x01u);

    /* Safe / disconnect state */
    assert(tb520fu_ps5169::setSafe(wr));
    assert(regs[0x40] == 0x80u && regs[0xa0] == 0x02u && regs[0x8d] == 0x00u &&
           regs[0x90] == 0x00u && regs[0xa1] == 0x00u);
}

static void make_ucsi_read(uint8_t *msg, uint32_t cci, const uint8_t *msgin, uint32_t len)
{
    memset(msg, 0, 64);
    ucsi_put32(msg + 0, QCOM_UCSI_OWNER);
    ucsi_put32(msg + 4, 1u);
    ucsi_put32(msg + 8, kUcsiOpRead);
    ucsi_put32(msg + 12 + kUcsiOffVersion, 0x0120u);
    ucsi_put32(msg + 12 + kUcsiOffCci, cci);
    if (msgin && len) memcpy(msg + 12 + kUcsiOffMessageIn, msgin, len);
}

static void test_ucsi_handshake_and_roles()
{
    QcomUcsi u{};
    uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    uint8_t rx[64];

    assert(ucsi_start(&u, out) == 12u);
    assert(u.state == kUcsiFirstRead);

    /* First read: idle -> sends RESET */
    make_ucsi_read(rx, 0u, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiResetting);

    /* Reset complete -> enables basic notifications */
    make_ucsi_read(rx, kUcsiCciResetComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiEnablingBasic);

    /* Basic complete -> ACK -> GET_CAPABILITY */
    make_ucsi_read(rx, kUcsiCciCommandComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiInitAck);
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiReadingCapability);

    /* Capability response: 1 connector */
    uint8_t cap[16] = {};
    cap[4] = 1u;
    make_ucsi_read(rx, kUcsiCciCommandComplete | (16u << 8), cap, 16);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiReadingConnectorCapability);

    /* Connector capability -> initial GET_CONNECTOR_STATUS */
    uint8_t ccap[4] = {0xffu, 0x01u, 0, 0};
    make_ucsi_read(rx, kUcsiCciCommandComplete | (4u << 8), ccap, 4);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiReadingInitialStatus);

    /* Initial status: connected UFP peripheral (partner=2, usb=1, connected=1) */
    uint8_t st[8] = {};
    const uint32_t ufpStatus = (1u << 19) | (1u << 21) | (2u << 29);
    ucsi_put32(st, ufpStatus);
    make_ucsi_read(rx, kUcsiCciCommandComplete | (8u << 8), st, 8);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.status_valid == 1 && u.connected == 1 && u.usb == 1 && u.partner == kUcsiPartnerUfp);

    /* Complete init -> Ready */
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiEnablingChanges);
    make_ucsi_read(rx, kUcsiCciCommandComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) == 0u);
    assert(u.state == kUcsiReady);

    /* Simulate cable detach change event on connector 1 */
    make_ucsi_read(rx, (1u << 1), nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.state == kUcsiAskStatus);
    memset(st, 0, sizeof st);
    make_ucsi_read(rx, kUcsiCciCommandComplete | (8u << 8), st, 8);
    assert(ucsi_receive(&u, rx, sizeof rx, out) > 12u);
    assert(u.status_valid == 1 && u.connected == 0 && u.partner == 0);
    make_ucsi_read(rx, kUcsiCciAckComplete, nullptr, 0);
    assert(ucsi_receive(&u, rx, sizeof rx, out) == 0u);
    assert(u.state == kUcsiReady && u.changes == 1u);
}

static void test_lapis_roles()
{
    using namespace tb520fu_otg;
    auto update = [](int current, uint32_t status) {
        QcomUcsi u{};
        uint8_t bytes[8]{};
        ucsi_put32(bytes, status);
        ucsi_parse_status(&u, bytes, sizeof bytes);
        return requestedRole(current, u.connected, u.usb, u.partner);
    };
    int role = kRoleDevice;
    const uint32_t charger[] = {0x200b0a04, 0x400b0800, 0x400b0000, 0x00005804};
    for (auto s : charger) {
        role = update(role, s);
        assert(role == kRoleDevice);
    }
    role = update(role, 0x803d5804); // B-100 cable + USB keyboard
    assert(role == kRoleHost);
    assert(update(role, 0x400b0800) == kRoleHost); // no forced teardown
    assert(update(role, 0) == kRoleHost);
    assert(update(role, 0x20295804) == kRoleDevice); // PC
    for (unsigned bits=0; bits<32; ++bits) {
        const unsigned partner = bits >> 2;
        const uint32_t status = (partner << 29) | ((bits & 2) << 20) | ((bits & 1) << 19);
        const bool host = (bits & 3) == 3 && (partner == 2 || partner == 4);
        assert(update(kRoleDevice, status) == (host ? kRoleHost : kRoleDevice));
        assert(update(kRoleBlocked, status) == kRoleBlocked);
    }
}

int main()
{
    test_lapis_roles();
    test_ps5169();
    test_ucsi_handshake_and_roles();
    printf("PASS: test_otg_host\n");
    return 0;
}
