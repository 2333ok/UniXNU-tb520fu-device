// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuBluetooth/Tb710fuBluetooth.cpp
// Adapted from UniXNU-tb710fu@4c507c1 for lapis. QUP2 SE6 is hsuart0,
// distinct from the Pogo keyboard (SE2). macOS consumes H4 via cu.BLTH.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSData.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>

#include "Tb520fuBluetoothBoard.h"
#include "Tb520fuBluetoothClock.h"
#include "LapisBtFirmware.h"
#include "Tb520fuBluetoothGeni.h"
#include "Tb520fuBluetoothHci.h"
#include "Tb520fuBluetoothHciShim.h"
#include "Tb520fuBluetoothPower.h"
#include "Tb520fuBluetoothQca.h"
#include "qbt_transport.h"

/* Evidence, for a later ioreg/COM5 read: [0] stage (negative = the stage that failed), [1] last error,
 * [2] QUP2 wrapper hardware version, [3] SE protocol id, [4] tx FIFO words | rx FIFO words << 16,
 * [5] GCC RCG command word, [6] GCC RCG cfg, [7] GCC branch register, [8] baud, [9] clock divider,
 * [10] ROM product id, [11] ROM version, [12] patch file product id, [13] patch file patch version,
 * [14] patch segments, [15] NVM segments, [16] board id, [17] NVM tags, [18] BD_ADDR word 0,
 * [19] BD_ADDR word 1, [20] CTS, [21] flow control, [22] firmware patch bytes, [23] firmware nvm bytes */
extern "C" {
volatile int32_t native_tb520fu_bt_stats[24];
char native_tb520fu_bt_text[96];
}

namespace {

constexpr uint32_t kHwVerReg = 0x4; /* QUPV3_HW_VER_REG in qcom-geni-se.c */
constexpr uint32_t kMaxBaudPlan = 4000000u;
constexpr uint32_t kHciEventCap = 260u; /* largest HCI event on this transport */

struct Window {
    IOMemoryMap *map;
    volatile uint8_t *va;
};

bool mapWindow(Window &w, uint64_t base, uint64_t size)
{
    IODeviceMemory *memory = IODeviceMemory::withRange((IOPhysicalAddress)base, (IOByteCount)size);
    w.map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (memory) memory->release();
    w.va = w.map ? reinterpret_cast<volatile uint8_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

void unmapWindow(Window &w)
{
    if (w.map) w.map->release();
    w.map = nullptr;
    w.va = nullptr;
}

/* Every MMIO access in this file is one aligned 32-bit volatile load or store. memcpy, bzero and memset
 * never see a Window: the firmware buffers that get copied are IOMallocData pointers, ordinary memory. */
inline uint32_t rd32(const Window &w, uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t *>(w.va + offset);
}

inline void wr32(const Window &w, uint32_t offset, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(w.va + offset) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

inline void barrierSy() { __asm__ volatile("dsb sy" ::: "memory"); }

Window gSe, gGcc, gWrapper, gTlmm;
bool gMapped;
TbBtGeni gGeni;
TbBtH4Parser gParser;
TbBtPowerState gPower;
TbBtClockPlan gPlan;
TbBtQcaStats gQcaStats;
uint8_t gBdAddr[6];
char gBuildLabel[64];
uint32_t gBuildLabelLen;

struct Config {
    uint32_t level;
    uint32_t log;
    uint32_t speed;
    uint8_t bdAddr[6];
    bool bdAddrSet;
    bool allowLe2mPhy;
};
Config gCfg;

#define btprintf(...)                       \
    do {                                    \
        if (gCfg.log) printf("TB520FU BT: " __VA_ARGS__); \
    } while (0)

uint64_t nowNs()
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

void delayUs(uint32_t us) { IODelay(us); }
void delayMs(uint32_t ms) { IOSleep(ms); }

/* ---- op tables handed to the portable cores ---------------------------------------------------- */

uint32_t geniRead(void *, uint32_t offset) { return rd32(gSe, offset); }
void geniWrite(void *, uint32_t offset, uint32_t value) { wr32(gSe, offset, value); }
void geniBarrier(void *) { barrierSy(); }
void geniDelay(void *, uint32_t us) { delayUs(us); }
uint64_t geniNow(void *) { return nowNs(); }
void geniNote(void *, const char *what, uint32_t a, uint32_t b) { btprintf("%s %08x %08x\n", what, a, b); }

const TbBtGeniOps kGeniOps = {geniRead, geniWrite, geniBarrier, geniDelay, geniNow, geniNote, nullptr};

/* Tb520fuBluetoothClock.h uses offsets inside the GCC region (cmd_rcgr 0x1e760 of a 0x1f4200 block),
 * so the window starts at TB_BT_GCC_PHYS and the offsets are passed through unchanged. */
uint32_t clockRead(void *, uint32_t offset) { return rd32(gGcc, offset); }
void clockWrite(void *, uint32_t offset, uint32_t value) { wr32(gGcc, offset, value); }
void clockDelay(void *, uint32_t us) { delayUs(us); }
const TbBtClockIo kClockIo = {clockRead, clockWrite, clockDelay, nullptr};

uint32_t pinRead(void *, uint32_t offset) { return rd32(gTlmm, offset); }
void pinWrite(void *, uint32_t offset, uint32_t value) { wr32(gTlmm, offset, value); }
void pinDelay(void *, uint32_t ms) { delayMs(ms); }
const TbBtPowerIo kPowerIo = {pinRead, pinWrite, pinDelay, nullptr};

/* ---- event tap and receive ring ---------------------------------------------------------------- */

struct Tap {
    bool want;
    uint16_t opcode;
    bool got;
    int kind;
    uint8_t status;
    uint8_t data[64];
    uint32_t len;
};

Tap gTap;
void rxSink(void *, uint8_t type, const uint8_t *body, uint32_t len)
{
    if (type != TB_BT_H4_EVT || len < 1u) return;
    if (body[0] == TB_BT_EVT_CMD_COMPLETE) {
        uint16_t op = 0;
        uint8_t status = 0;
        const uint8_t *params = nullptr;
        uint32_t plen = 0;
        if (!tb_bt_hci_parse_cmd_complete(body, len, &op, &status, &params, &plen)) return;
        if (gTap.want && !gTap.got && op == gTap.opcode) {
            gTap.kind = TB_BT_QCA_REPLY_CC;
            gTap.status = status;
            gTap.len = plen > 64u ? 64u : plen;
            for (uint32_t i = 0; i < gTap.len; ++i) gTap.data[i] = params[i];
            gTap.got = true;
        }
    } else if (body[0] == TB_BT_EVT_CMD_STATUS) {
        uint16_t op = 0;
        uint8_t status = 0;
        if (!tb_bt_hci_parse_cmd_status(body, len, &op, &status)) return;
        if (gTap.want && !gTap.got && op == gTap.opcode) {
            gTap.kind = TB_BT_QCA_REPLY_CS;
            gTap.status = status;
            gTap.len = 0;
            gTap.got = true;
        }
    } else if (body[0] == TB_BT_EVT_VENDOR && gTap.want && !gTap.got && len >= 3u) {
        gTap.kind = TB_BT_QCA_REPLY_VSE;
        gTap.status = body[2];
        gTap.len = (len - 3u) > 64u ? 64u : (len - 3u);
        for (uint32_t i = 0; i < gTap.len; ++i) gTap.data[i] = body[3u + i];
        gTap.got = true;
    }
}

/* Drains the FIFO into the parser. Returns bytes taken. */
uint32_t rxPump()
{
    uint32_t total = 0;
    for (unsigned round = 0; round < 8u; ++round) {
        uint8_t bytes[kHciEventCap];
        uint32_t got = 0;
        const int rc = tb_bt_geni_read(&gGeni, bytes, sizeof bytes, &got);
        if (got) {
            total += got;
            (void)tb_bt_h4_parser_feed(&gParser, bytes, got);
        }
        if (rc != TB_BT_GENI_OK) native_tb520fu_bt_stats[1] = -rc;
        if (!got) break;
    }
    return total;
}

void tapArm(uint16_t opcode)
{
    gTap.want = true;
    gTap.opcode = opcode;
    gTap.got = false;
    gTap.kind = TB_BT_QCA_REPLY_NONE;
    gTap.status = 0xffu;
    gTap.len = 0u;
}

int hciWait(uint32_t timeoutMs)
{
    const uint64_t deadline = nowNs() + (uint64_t)timeoutMs * 1000000ull;
    while (nowNs() < deadline) {
        rxPump();
        if (gTap.got) return 0;
        delayUs(50);
    }
    rxPump();
    return gTap.got ? 0 : -ETIMEDOUT;
}

int hciSend(uint16_t opcode, const uint8_t *params, uint8_t plen)
{
    uint8_t packet[4u + 255u];
    const uint32_t len = tb_bt_hci_command_packet(opcode, params, plen, packet, sizeof packet);
    if (!len) return -EINVAL;
    const int wrote = tb_bt_geni_write(&gGeni, packet, len);
    if (wrote <= 0) return wrote ? wrote : -EIO;
    return 0;
}

/* One transaction at a time: the tap is the module-wide gTap, which rxSink fills. */
int hciTransact(uint16_t opcode, const uint8_t *params, uint8_t plen, uint32_t timeoutMs, Tap *snapshot)
{
    tapArm(opcode);
    const int rc = hciSend(opcode, params, plen);
    if (rc) return rc;
    const int waited = hciWait(timeoutMs);
    if (snapshot) *snapshot = gTap;
    return waited;
}

/* ---- QCA loader plumbing ------------------------------------------------------------------------ */

int qcaSend(void *, uint16_t opcode, const uint8_t *params, uint8_t plen) { return hciSend(opcode, params, plen); }

int qcaWait(void *, uint16_t opcode, TbBtQcaReply *out, uint32_t timeoutMs)
{
    tapArm(opcode);
    if (hciWait(timeoutMs) != 0 || !gTap.got) {
        out->kind = TB_BT_QCA_REPLY_TIMEOUT;
        out->len = 0u;
        return -1;
    }
    out->kind = gTap.kind;
    out->status = gTap.status;
    out->len = gTap.len;
    for (uint32_t i = 0; i < gTap.len; ++i) out->data[i] = gTap.data[i];
    return 0;
}

void qcaNote(void *, const char *what, uint32_t a, uint32_t b) { btprintf("qca %s %08x %08x\n", what, a, b); }
void qcaDelay(void *, uint32_t ms) { delayMs(ms); }

const TbBtQcaIo kQcaIo = {qcaSend, qcaWait, qcaDelay, qcaNote, nullptr};

/* ---- firmware ----------------------------------------------------------------------------------- */

template <size_t N>
uint8_t *copyFirmware(const uint8_t (&image)[N], uint32_t *size)
{
    auto *copy=static_cast<uint8_t *>(IOMallocData(N));
    if (copy) { memcpy(copy,image,N); *size=N; }
    return copy;
}

/* ---- stages ------------------------------------------------------------------------------------- */

bool failStage(int stage, int error)
{
    native_tb520fu_bt_stats[1] = error;
    native_tb520fu_bt_stats[0] = -stage;
    btprintf("stage %d failed (%d)\n", stage, error);
    return false;
}

uint8_t baudCode(uint32_t baud)
{
    /* enum qca_baudrate in btqca.h, in declaration order; only the rates this board can clock. */
    switch (baud) {
    case 115200u: return 0u;
    case 921600u: return 10u;
    case 3000000u: return 14u;
    case 3200000u: return 17u;
    case 4000000u: return 15u;
    default: return 0xffu;
    }
}

bool stagePower()
{
    native_tb520fu_bt_stats[0] = 1;
    if (!mapWindow(gSe, TB_BT_SE_PHYS, TB_BT_SE_BYTES) ||
        !mapWindow(gGcc, TB_BT_GCC_PHYS, TB_BT_GCC_BYTES) ||
        !mapWindow(gWrapper, TB_BT_WRAPPER_PHYS, TB_BT_WRAPPER_BYTES) ||
        !mapWindow(gTlmm, TB_BT_TLMM_PHYS, TB_BT_TLMM_BYTES)) {
        return failStage(1, -ENODEV);
    }
    gMapped = true;
    const uint32_t hw = rd32(gWrapper, kHwVerReg);
    native_tb520fu_bt_stats[2] = (int32_t)hw;
    btprintf("QUP2 hw-version %08x (QUP >= 2.5 means oversampling 16)\n", (unsigned)hw);

    const TbBtRailOps *rails = tb520fu_bluetooth_rail_provider();
    if (tb_bt_power_on(&kPowerIo, rails, &gPower)) return failStage(1, -EIO);
    btprintf("power bt_en=%u wlan_en=%u sw_ctrl=%u rails=%u\n", (unsigned)gPower.bt_en_high,
             (unsigned)gPower.wlan_en_high, (unsigned)gPower.sw_ctrl_high,
             (unsigned)gPower.rail_provider);

    if (tb_bt_geni_probe(&gGeni, &kGeniOps)) return failStage(1, -EINVAL);
    native_tb520fu_bt_stats[3] = (int32_t)gGeni.proto;
    native_tb520fu_bt_stats[4] = (int32_t)(gGeni.tx_depth_words | (gGeni.rx_depth_words << 16));
    btprintf("se proto=%u tx=%u words width=%u rx=%u words\n", (unsigned)gGeni.proto,
             (unsigned)gGeni.tx_depth_words, (unsigned)gGeni.tx_width_bits, (unsigned)gGeni.rx_depth_words);
    if (gGeni.proto != 2u) {
        /* enum geni_se_protocol_type: UART is 2, 255 means no protocol firmware. Loading it needs
         * qcom_scm, which this kernel does not have; the boot chain has to have done that. */
        btprintf("SE does not carry the UART protocol firmware (%u); no SCM loader in this kernel\n",
                 (unsigned)gGeni.proto);
        return failStage(1, -EPROTONOSUPPORT);
    }

    if (tb_bt_clock_plan(TB_BT_INIT_SPEED, &gPlan)) return failStage(1, -EINVAL);
    TbBtClockEvidence evidence = {};
    if (!tb_bt_clock_vote(&kClockIo, true, &evidence)) return failStage(1, -EIO);
    if (tb_bt_clock_program(&kClockIo, &gPlan, &evidence)) return failStage(1, -ETIMEDOUT);
    native_tb520fu_bt_stats[5] = (int32_t)evidence.cmd;
    native_tb520fu_bt_stats[6] = (int32_t)evidence.cfg;
    native_tb520fu_bt_stats[7] = (int32_t)evidence.branch_after;
    btprintf("rcg cmd=%08x cfg=%08x m=%08x n=%08x d=%08x branch %08x->%08x\n", (unsigned)evidence.cmd,
             (unsigned)evidence.cfg, (unsigned)evidence.m, (unsigned)evidence.n, (unsigned)evidence.d,
             (unsigned)evidence.branch_before, (unsigned)evidence.branch_after);

    gGeni.baud = gPlan.baud;
    gGeni.clk_rate = gPlan.rate;
    gGeni.clk_div = gPlan.clk_div;
    if (tb_bt_geni_set_rate(&gGeni, gPlan.baud, gPlan.rate, gPlan.clk_div)) return failStage(1, -EINVAL);
    if (tb_bt_geni_config(&gGeni)) return failStage(1, -EIO);
    if (tb_bt_geni_set_flow(&gGeni, true)) return failStage(1, -EIO);
    native_tb520fu_bt_stats[8] = (int32_t)gGeni.baud;
    native_tb520fu_bt_stats[9] = (int32_t)gGeni.clk_div;
    native_tb520fu_bt_stats[20] = tb_bt_geni_cts(&gGeni) ? 1 : 0;
    native_tb520fu_bt_stats[21] = gGeni.flow ? 1 : 0;
    btprintf("uart %u baud, serial clock %u div %u, flow control on, cts=%u\n", (unsigned)gGeni.baud,
             (unsigned)gGeni.clk_rate, (unsigned)gGeni.clk_div, (unsigned)(native_tb520fu_bt_stats[20] != 0));
    return true;
}

bool stageResetAndVersion()
{
    native_tb520fu_bt_stats[0] = 2;
    /* btqca's flow relies on the reset after the NVM download, not before it. The task list asks this
     * stage for a Reset first, so it is sent best-effort: a ROM that ignores 0x0C03 before the patch
     * must not take the whole stage down with it. */
    Tap reset = {};
    const int resetRc = hciTransact(TB_BT_OP_RESET, nullptr, 0u, 1000u, &reset);
    btprintf("hci reset (rom) rc=%d status=%02x\n", resetRc, reset.got ? (unsigned)reset.status : 0xffu);
    if (!reset.got) {
        /* status=ff alone cannot tell "the module never drove RX" from "it answered and we missed
         * it". These are reads only: the RX FIFO word count and the two status registers say
         * whether any byte ever arrived. A word count of 0 with S_IRQ clean means the line is
         * idle/floating - the module is not powered up far enough to talk - whereas a non-zero
         * count with rx_irq errors means it is talking but the framing or the read path is wrong.
         *
         * The three extra fields exist because the obvious next question is whether we are even
         * allowed to receive, and whether the command really left the controller.
         *   rfr        UART_MANUAL_RFR. tb_bt_geni_set_flow(true) leaves it at 0, which means the
         *              receiver is open; bit 31 set with bit 1 set means we are asserting RFR not
         *              ready and no module could ever deliver a byte. Reading it back is the only
         *              way to know which state the hardware is actually in, rather than which state
         *              the call sequence intends.
         *   tx_fifo    TX FIFO word count. Non-zero after the write means the command is still
         *              queued, so RX has nothing to answer yet.
         *   m_cmd      M_GENI_CMD_ACTIVE/alive bits from GENI_STATUS, so a stuck main-side command
         *              is visible instead of being guessed from a timeout. */
        btprintf("hci reset diag: rxfifo=%u s_irq=%08x m_irq=%08x geni_status=%08x"
                 " rfr=%08x tx_fifo=%u\n",
                 (unsigned)(geniRead(nullptr, TB_GENI_RX_FIFO_STATUS) & TB_RX_FIFO_WC_MASK),
                 (unsigned)geniRead(nullptr, TB_GENI_S_IRQ_STATUS),
                 (unsigned)geniRead(nullptr, TB_GENI_M_IRQ_STATUS),
                 (unsigned)geniRead(nullptr, TB_GENI_STATUS),
                 (unsigned)geniRead(nullptr, TB_UART_MANUAL_RFR),
                 (unsigned)(geniRead(nullptr, TB_GENI_TX_FIFO_STATUS) & TB_TX_FIFO_WC_MASK));
    }

    TbBtQcaVersion version = {};
    if (tb_bt_qca_read_version(&kQcaIo, &version)) return failStage(2, -EIO);
    native_tb520fu_bt_stats[10] = (int32_t)version.product_id;
    native_tb520fu_bt_stats[11] = (int32_t)version.rom_version;
    btprintf("rom product=%08x rom_version=%04x patch=%04x soc_id=%08x (version at reply+%u)\n",
             (unsigned)version.product_id, (unsigned)version.rom_version, (unsigned)version.patch_version,
             (unsigned)version.soc_id, (unsigned)version.parse_offset);
    for (unsigned i = 0; i < version.raw_len && i < 6u; ++i)
        btprintf("version[%u]=%02x\n", i, (unsigned)version.raw[i]);

    if (!gCfg.speed || gCfg.speed == TB_BT_INIT_SPEED) return true;
    TbBtClockPlan fast = {};
    if (tb_bt_clock_plan(gCfg.speed, &fast)) {
        btprintf("speed %u is not in the clock table; staying at %u\n", (unsigned)gCfg.speed,
                 (unsigned)gGeni.baud);
        return true;
    }
    const uint8_t code = baudCode(fast.baud);
    if (code == 0xffu) return failStage(2, -EINVAL);

    /* QCA WCN7850 baud switch (matches UniXNU-sheng qbt_linux.c:76-87):
     * 1. Flow control off (host RTS deasserted while switching).
     * 2. Send 0xFC48 at 115200 WITHOUT waiting for a reply (chip switches baud before replying).
     * 3. Wait 2 ms for the 5-byte command to leave TX, then switch host GCC clock + GENI rate.
     * 4. Turn flow control back ON and drain/settle the 0x92 reply at the new baud rate. */
    if (tb_bt_geni_set_flow(&gGeni, false)) return failStage(2, -EIO);
    uint32_t drained = 0;
    for (unsigned i = 0; i < 4u; ++i) {
        uint8_t junk[64];
        uint32_t got = 0;
        (void)tb_bt_geni_read(&gGeni, junk, sizeof junk, &got);
        drained += got;
    }
    const uint8_t baudParam = code;
    if (hciSend(TB_BT_QCA_SET_BAUD_OPCODE, &baudParam, 1u) < 0) return failStage(2, -EIO);
    delayMs(2u);
    TbBtClockEvidence evidence = {};
    if (tb_bt_clock_program(&kClockIo, &fast, &evidence)) return failStage(2, -ETIMEDOUT);
    if (tb_bt_geni_set_rate(&gGeni, fast.baud, fast.rate, fast.clk_div)) return failStage(2, -EINVAL);
    if (tb_bt_geni_set_flow(&gGeni, true)) return failStage(2, -EIO);
    delayMs(30u);
    for (unsigned i = 0; i < 4u; ++i) {
        uint8_t junk[64];
        uint32_t got = 0;
        (void)tb_bt_geni_read(&gGeni, junk, sizeof junk, &got);
        drained += got;
    }
    gPlan = fast;
    native_tb520fu_bt_stats[8] = (int32_t)gGeni.baud;
    native_tb520fu_bt_stats[9] = (int32_t)gGeni.clk_div;
    native_tb520fu_bt_stats[6] = (int32_t)evidence.cfg;
    btprintf("switched to %u baud (qca code %u, serial clock %u div %u, drained %u)\n", (unsigned)gGeni.baud,
             (unsigned)code, (unsigned)gGeni.clk_rate, (unsigned)gGeni.clk_div, (unsigned)drained);
    return true;
}

bool stageFirmware()
{
    native_tb520fu_bt_stats[0] = 3;
    uint32_t patchSize = 0, nvmSize = 0;
    uint8_t *patch = copyFirmware(lapisPatch, &patchSize);
    uint8_t *nvm = copyFirmware(lapisNvm, &nvmSize);
    if (!patch || !nvm) {
        if (patch) IOFreeData(patch, patchSize);
        if (nvm) IOFreeData(nvm, nvmSize);
        return failStage(3, -ENOENT);
    }
    native_tb520fu_bt_stats[22] = (int32_t)patchSize;
    native_tb520fu_bt_stats[23] = (int32_t)nvmSize;

    TbBtQcaTlv tlv = {};
    TbBtQcaPatch patchHdr = {};
    const int tlvRc = tb_bt_qca_tlv_parse(patch, patchSize, &tlv);
    if (tlvRc < 0 || tlv.type != TB_BT_QCA_TLV_PATCH ||
        tb_bt_qca_patch_parse(patch, patchSize, &patchHdr)) {
        IOFreeData(patch, patchSize);
        IOFreeData(nvm, nvmSize);
        return failStage(3, -EILSEQ);
    }
    if (tlvRc == 1)
        btprintf("patch TLV declares %u bytes after its 4-byte header but the file has %u\n",
                 (unsigned)tlv.length, (unsigned)patchSize);
    native_tb520fu_bt_stats[12] = (int32_t)patchHdr.product_id;
    native_tb520fu_bt_stats[13] = (int32_t)patchHdr.patch_version;
    btprintf("patch %s %u bytes type %u len %u product %04x patch %04x mode %u\n", TB_BT_FW_PATCH_NAME,
             (unsigned)patchSize, (unsigned)tlv.type, (unsigned)tlv.length, (unsigned)patchHdr.product_id,
             (unsigned)patchHdr.patch_version, (unsigned)patchHdr.download_mode);

    TbBtQcaNvm nvmInfo = {};
    const uint8_t code = baudCode(gGeni.baud);
    if (tb_bt_qca_nvm_prepare(nvm, nvmSize, code == 0xffu ? (uint8_t)TB_BT_QCA_BAUD_3200000 : code, &nvmInfo)) {
        IOFreeData(patch, patchSize);
        IOFreeData(nvm, nvmSize);
        return failStage(3, -EILSEQ);
    }
    /* Program the deterministic unicast BD_ADDR directly into NVM Tag 2 (TB_BT_QCA_TAG_BD_ADDR)
     * before downloading hmtnv20_Lapis.bin so WCN7850's baseband Page Scan correlator boots with the
     * real host address instead of the placeholder ad:5a:00:00:00:00. */
    {
        uint64_t seed = 0x5442353230425400ull;
        IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
        if (chosen) {
            OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
            if (id && id->getLength() >= sizeof(seed)) memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
            chosen->release();
        }
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned i = 0; i < 8; ++i) h = (h ^ ((seed >> (8 * i)) & 0xffu)) * 0x100000001b3ull;
        uint8_t addrBe[6];
        for (unsigned i = 0; i < 6; ++i) addrBe[i] = (uint8_t)(h >> (8 * i));
        addrBe[0] = (uint8_t)((addrBe[0] & 0xfeu) | 0x02u);
        uint8_t addrLe[6];
        for (unsigned i = 0; i < 6; ++i) addrLe[i] = addrBe[5u - i];
        const uint32_t tlvLen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
        const uint32_t end = (4u + tlvLen <= nvmSize) ? (4u + tlvLen) : nvmSize;
        unsigned allowDeepSleep = 0;
        PE_parse_boot_argn("tb520fu-bt-sleep", &allowDeepSleep, sizeof(allowDeepSleep));
        uint32_t off = 4u;
        while (off + 12u <= end) {
            const uint16_t tid = (uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8);
            const uint16_t tlen = (uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8);
            if (off + 12u + tlen > end) break;
            if (tid == TB_BT_QCA_TAG_BD_ADDR && tlen == 6u) {
                memcpy(nvm + off + 12u, addrLe, 6u);
                btprintf("nvm tag2 bdaddr patched %02x:%02x:%02x:%02x:%02x:%02x\n",
                         addrBe[0], addrBe[1], addrBe[2], addrBe[3], addrBe[4], addrBe[5]);
            } else if (!allowDeepSleep && tid == TB_BT_QCA_TAG_HCI && tlen >= 1u) {
                nvm[off + 12u] = (uint8_t)(nvm[off + 12u] & ~0x80u);
                btprintf("nvm tag17 ibs disabled (tb520fu-bt-sleep=0)\n");
            } else if (!allowDeepSleep && tid == TB_BT_QCA_TAG_DEEP_SLEEP && tlen >= 1u) {
                nvm[off + 12u] = (uint8_t)(nvm[off + 12u] & ~0x01u);
                btprintf("nvm tag27 deep-sleep disabled (tb520fu-bt-sleep=0)\n");
            }
            off += 12u + tlen;
        }
    }
    native_tb520fu_bt_stats[17] = (int32_t)nvmInfo.tags;
    btprintf("nvm %s %u bytes tags %u (hci %u, deep-sleep %u, bdaddr %u) baud code %u\n", TB_BT_FW_NVM_NAME,
             (unsigned)nvmSize, (unsigned)nvmInfo.tags, (unsigned)nvmInfo.tag_hci,
             (unsigned)nvmInfo.tag_deep_sleep, (unsigned)nvmInfo.tag_bd_addr,
             (unsigned)nvmInfo.baud_code_written);

    if (tb_bt_qca_download_patch(&kQcaIo, patch, patchSize, &gQcaStats)) {
        IOFreeData(patch, patchSize);
        IOFreeData(nvm, nvmSize);
        return failStage(3, -EIO);
    }
    native_tb520fu_bt_stats[14] = (int32_t)gQcaStats.patch_segments;
    btprintf("patch: %u segments (%u acked)\n", (unsigned)gQcaStats.patch_segments,
             (unsigned)gQcaStats.patch_acked);

    delayMs(10); /* btqca gives the controller 10 ms to settle before asking for the board id */

    uint16_t boardId = 0;
    if (tb_bt_qca_read_board_id(&kQcaIo, &boardId)) {
        IOFreeData(patch, patchSize);
        IOFreeData(nvm, nvmSize);
        return failStage(3, -EIO);
    }
    native_tb520fu_bt_stats[16] = (int32_t)boardId;
    btprintf("board id %u\n", (unsigned)boardId);

    if (tb_bt_qca_download_nvm(&kQcaIo, nvm, nvmSize, &gQcaStats)) {
        IOFreeData(patch, patchSize);
        IOFreeData(nvm, nvmSize);
        return failStage(3, -EIO);
    }
    native_tb520fu_bt_stats[15] = (int32_t)gQcaStats.nvm_segments;
    btprintf("nvm: %u segments (%u acked)\n", (unsigned)gQcaStats.nvm_segments, (unsigned)gQcaStats.nvm_acked);
    IOFreeData(patch, patchSize);
    IOFreeData(nvm, nvmSize);

    if (tb_bt_qca_disable_logging(&kQcaIo)) return failStage(3, -EIO);

    /* The authoritative reset: btqca performs it after the NVM and before the build info. */
    Tap reset = {};
    if (hciTransact(TB_BT_OP_RESET, nullptr, 0u, 2000u, &reset) || !reset.got || reset.status != 0u)
        return failStage(3, -EIO);
    btprintf("hci reset ok\n");

    if (tb_bt_qca_read_build_info(&kQcaIo, (uint8_t *)gBuildLabel, (uint32_t)sizeof gBuildLabel,
                                  &gBuildLabelLen) == 0) {
        const uint32_t at = gBuildLabelLen < sizeof gBuildLabel ? gBuildLabelLen : (uint32_t)sizeof gBuildLabel - 1u;
        gBuildLabel[at] = 0;
        btprintf("build info: %s\n", gBuildLabel);
    } else {
        btprintf("build info unavailable (non-fatal)\n");
    }

    if (tb_bt_qca_read_bdaddr(&kQcaIo, gBdAddr)) return failStage(3, -EIO);
    native_tb520fu_bt_stats[18] = (int32_t)((uint32_t)gBdAddr[0] | ((uint32_t)gBdAddr[1] << 8) |
                                            ((uint32_t)gBdAddr[2] << 16) | ((uint32_t)gBdAddr[3] << 24));
    native_tb520fu_bt_stats[19] = (int32_t)((uint32_t)gBdAddr[4] | ((uint32_t)gBdAddr[5] << 8));
    btprintf("bd addr %02x:%02x:%02x:%02x:%02x:%02x\n", (unsigned)gBdAddr[0], (unsigned)gBdAddr[1],
             (unsigned)gBdAddr[2], (unsigned)gBdAddr[3], (unsigned)gBdAddr[4], (unsigned)gBdAddr[5]);

    if (gCfg.bdAddrSet) {
        bool allZero = true, allOnes = true;
        for (unsigned i = 0; i < 6u; ++i) {
            allZero = allZero && gBdAddr[i] == 0u;
            allOnes = allOnes && gBdAddr[i] == 0xffu;
        }
        if (!allZero && !allOnes) {
            btprintf("controller already has an address; the configured one is not written\n");
        } else if (tb_bt_qca_write_bdaddr(&kQcaIo, gCfg.bdAddr) == 0 &&
                   tb_bt_qca_read_bdaddr(&kQcaIo, gBdAddr) == 0) {
            btprintf("bd addr now %02x:%02x:%02x:%02x:%02x:%02x\n", (unsigned)gBdAddr[0], (unsigned)gBdAddr[1],
                     (unsigned)gBdAddr[2], (unsigned)gBdAddr[3], (unsigned)gBdAddr[4], (unsigned)gBdAddr[5]);
        } else {
            btprintf("bd addr write failed (non-fatal)\n");
        }
    }
    return true;
}

/* ---- configuration ----------------------------------------------------------------------------- */

int hexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseBdAddr(const char *text, uint8_t out[6])
{
    unsigned at = 0;
    for (unsigned i = 0; i < 6u; ++i) {
        while (text[at] == ' ' || text[at] == ':') at++;
        const int hi = hexNibble(text[at]);
        const int lo = hexNibble(text[at + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
        at += 2;
        if (i < 5u && text[at] != ':') return false;
        if (text[at] == ':') at++;
    }
    return true;
}

void readConfig()
{
    uint32_t level = 0;
    gCfg.log = 1u;
    gCfg.speed = 3000000u; /* matches SM8650 caihong WCN7850 3 Mbaud operating rate */
    gCfg.level = PE_parse_boot_argn("bt", &level, sizeof level) ? level : 0u;
    if (gCfg.level > 4u) gCfg.level = 4u;
    uint32_t value = 0;
    gCfg.allowLe2mPhy = false;
    if (PE_parse_boot_argn("tb520fu-bt-log", &value, sizeof value)) gCfg.log = value;
    if (PE_parse_boot_argn("tb520fu-bt-le2m", &value, sizeof value)) gCfg.allowLe2mPhy = (value != 0u);
    if (PE_parse_boot_argn("tb520fu-bt-speed", &value, sizeof value) && value >= 115200u &&
        value <= kMaxBaudPlan)
        gCfg.speed = value;
    char addr[32] = {};
    if (PE_parse_boot_argn("tb520fu-bt-bdaddr", addr, sizeof addr) && parseBdAddr(addr, gCfg.bdAddr))
        gCfg.bdAddrSet = true;
}

void setText(const char *text)
{
    unsigned at = 0;
    for (; text[at] && at < sizeof native_tb520fu_bt_text - 1u; ++at) native_tb520fu_bt_text[at] = text[at];
    native_tb520fu_bt_text[at] = 0;
}

void teardown()
{
    unmapWindow(gSe);
    unmapWindow(gGcc);
    unmapWindow(gWrapper);
    unmapWindow(gTlmm);
    gMapped = false;
}

}  // namespace

/* ---- bring-up thread --------------------------------------------------------------------------- */

namespace {

bool bringUp()
{
    tb_bt_h4_parser_init(&gParser, rxSink, nullptr);
    setText("mapping");
    if (!stagePower()) {
        setText(!gMapped ? "mapping" : (gGeni.proto == 2u ? "stage1" : "no uart se firmware"));
        tb_bt_power_off(&kPowerIo, tb520fu_bluetooth_rail_provider());
        teardown();
        return false;
    }
    if (gCfg.level < 2u) {
        setText("stage1 ok");
        teardown();
        return true;
    }
    if (!stageResetAndVersion()) {
        setText("stage2");
        tb_bt_power_off(&kPowerIo, tb520fu_bluetooth_rail_provider());
        teardown();
        return false;
    }
    if (gCfg.level < 3u) {
        setText("stage2 ok");
        teardown();
        return true;
    }
    if (!stageFirmware()) {
        setText("stage3");
        tb_bt_power_off(&kPowerIo, tb520fu_bluetooth_rail_provider());
        teardown();
        return false;
    }
    if (gCfg.level < 4u) {
        setText("stage3 ok");
        teardown();
        return true;
    }
    setText("stage4");
    native_tb520fu_bt_stats[0] = 4;
    return true;
}

void btWorker(void *, wait_result_t)
{
    if (!gCfg.level) {
        thread_terminate(current_thread());
        return;
    }
    /* Brief settle for WCN7850 rails / CDC console without delaying Bluetooth bring-up by 7 s. */
    IOSleep(1000);
    if (!bringUp()) {
        btprintf("bring-up stopped at %s\n", native_tb520fu_bt_text);
        if (native_tb520fu_bt_stats[0] > 0) native_tb520fu_bt_stats[0] = -(int32_t)gCfg.level;
        thread_terminate(current_thread());
        return;
    }
    if (native_tb520fu_bt_stats[0] != 4) {
        btprintf("stage %d complete; stopping before the HCI service (bt=%u)\n",
                 native_tb520fu_bt_stats[0], (unsigned)gCfg.level);
        thread_terminate(current_thread());
        return;
    }

    /* bt=4: expose native macOS /dev/cu.BLTH serial HCI + /arm-io/bluetooth IOService
     * (matching SM8650 caihong PadBluetooth.cpp:407-431) so macOS bluetoothd & System Settings work.
     * gBdAddr is in HCI little-endian order (from Read_BD_ADDR); convert to big-endian for Apple
     * local-mac-address / /chosen/mac-address-bluetooth0. */
    uint8_t btAddr[6] = {};
    for (unsigned i = 0; i < 6; ++i) btAddr[i] = gBdAddr[5u - i];
    if ((btAddr[0] & 1u) || (btAddr[0] == 0 && btAddr[1] == 0 && btAddr[2] == 0 && btAddr[3] == 0)) {
        uint64_t seed = 0x5442353230425400ull;
        IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
        if (chosen) {
            OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
            if (id && id->getLength() >= sizeof(seed)) memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
            chosen->release();
        }
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned i = 0; i < 8; ++i) h = (h ^ ((seed >> (8 * i)) & 0xffu)) * 0x100000001b3ull;
        for (unsigned i = 0; i < 6; ++i) btAddr[i] = (uint8_t)(h >> (8 * i));
        /* btAddr is big-endian (Apple local-mac-address order): byte 0 is OUI MSB (unicast + LAA).
         * tb_bt_qca_write_bdaddr() expects HCI little-endian order (matching Read_BD_ADDR) and swaps
         * to big-endian on the wire for QCA 0xFC14, so pass reversed bytes here so the controller's
         * over-the-air BD_ADDR matches local-mac-address and never sets the multicast bit. */
        btAddr[0] = (uint8_t)((btAddr[0] & 0xfeu) | 0x02u);
        uint8_t btAddrLe[6];
        for (unsigned i = 0; i < 6; ++i) btAddrLe[i] = btAddr[5u - i];
        if (tb_bt_qca_write_bdaddr(&kQcaIo, btAddrLe) == 0 &&
            tb_bt_qca_read_bdaddr(&kQcaIo, gBdAddr) == 0) {
            btprintf("bd addr programmed %02x:%02x:%02x:%02x:%02x:%02x\n",
                     gBdAddr[5], gBdAddr[4], gBdAddr[3], gBdAddr[2], gBdAddr[1], gBdAddr[0]);
        }
    }

    static uint64_t gBtIdleEvent = 0;
    auto btIdleWait = [](uint64_t ticket, uint32_t ms) {
        if (!ms) return;
        const wait_result_t asserted =
            assert_wait_timeout((event_t)&gBtIdleEvent, THREAD_UNINT, ms, kMillisecondScale);
        if (asserted != THREAD_WAITING) return;
        if (__atomic_load_n(&gBtIdleEvent, __ATOMIC_ACQUIRE) != ticket) {
            clear_wait(current_thread(), THREAD_AWAKENED);
            return;
        }
        thread_block(THREAD_CONTINUE_NULL);
    };

    static const struct qbt_transport_ops kTtyOps = {
        nullptr,
        [](void *) {
            __atomic_fetch_add(&gBtIdleEvent, 1ull, __ATOMIC_RELEASE);
            thread_wakeup((event_t)&gBtIdleEvent);
        },
        [](void *, bool on) -> int {
            qbt_transport_power_result(on, 0, gBuildLabel, gGeni.baud);
            __atomic_fetch_add(&gBtIdleEvent, 1ull, __ATOMIC_RELEASE);
            thread_wakeup((event_t)&gBtIdleEvent);
            return 0;
        }
    };
    const int ttyRc = qbt_transport_init(&kTtyOps);
    qbt_transport_power_result(true, 0, gBuildLabel, gGeni.baud);
    btprintf("cu.BLTH tty init rc=%d baud=%u addr=%02x:%02x:%02x:%02x:%02x:%02x\n",
             ttyRc, (unsigned)gGeni.baud,
             btAddr[0], btAddr[1], btAddr[2], btAddr[3], btAddr[4], btAddr[5]);

    IOService *radio = new IOService;
    if (radio && radio->init()) {
        radio->setName("bluetooth");
        radio->setProperty("compatible", "qcom,wcn7850-bt");
        radio->setProperty("device_type", "bluetooth");
        uint32_t serialEncoding = 3u; /* macOS 26C5035r serial HCI transport */
        uint32_t speed = gGeni.baud;
        radio->setProperty("transport-encoding", &serialEncoding, sizeof(serialEncoding));
        radio->setProperty("transport-speed", &speed, sizeof(speed));
        radio->setProperty("local-mac-address", btAddr, 6);
        IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
        if (chosen) {
            chosen->setProperty("mac-address-bluetooth0", btAddr, 6);
            chosen->release();
        }
        if (radio->attach(IOService::getPlatform())) {
            radio->registerService();
            btprintf("published native macOS bluetooth IOService (transport=3, /dev/cu.BLTH)\n");
        } else {
            radio->release();
        }
    } else if (radio) {
        radio->release();
    }

    /* Non-blocking H4 bridge between /dev/cu.BLTH (bluetoothd) and 3 Mbaud GENI UART,
     * with QCA IBS (0xFE sleep / 0xFD wake / 0xFC wake-ack) framing and Broadcom/Apple
     * VSC compatibility shim (0xfc79/0xfc5a/0xfc01/0x0c5a/0x0c5b + LE oat). */
    static Tb520fuBtVscShim gVscShim = {};
    auto deliverShimRx = [](const uint8_t *p, size_t n) -> size_t {
        return qbt_transport_receive(p, (uint32_t)n);
    };
    static constexpr uint8_t kIbsWakeAck  = 0xfcu;
    static constexpr uint8_t kIbsWakeInd  = 0xfdu;
    static constexpr uint8_t kIbsSleepInd = 0xfeu;

    bool wasActive = false;
    bool ibsAsleep = false;
    uint32_t ibsWakeTimeouts = 0;
    uint64_t summaryDueNs = 0;
    uint8_t buf[256];

    auto processUartRx = [&](bool deliverToTty) -> bool {
        if (deliverToTty) {
            gVscShim.drainRx(deliverShimRx);
            if (gVscShim.rxSpace() < sizeof(buf) + 1) return false;
        }
        uint32_t rxLen = 0;
        (void)tb_bt_geni_read(&gGeni, buf, sizeof(buf), &rxLen);
        if (!rxLen) return false;
        uint8_t filtered[257];
        size_t filtLen = 0;
        for (uint32_t i = 0; i < rxLen; ++i) {
            const uint8_t b = buf[i];
            if (gVscShim.rxFramer.pos == 0) {
                if (b == kIbsSleepInd) {
                    ibsAsleep = true;
                    continue;
                }
                if (b == kIbsWakeInd) {
                    ibsAsleep = false;
                    const uint8_t ack = kIbsWakeAck;
                    (void)tb_bt_geni_write_ignore_cts(&gGeni, &ack, 1u);
                    continue;
                }
                if (b == kIbsWakeAck) {
                    ibsAsleep = false;
                    continue;
                }
            }
            const uint8_t value = gVscShim.filterRxByte(gVscShim.rxFramer, b, deliverToTty);
            if (!deliverToTty) continue;
            // Hold the opcode low byte until the high byte arrives, even across FIFO reads.
            const auto &frame = gVscShim.rxFramer;
            if (frame.hdr[0] == 4 && frame.hdr[1] == 0x0f && frame.hdr[2] == 4) {
                if (frame.pos == 6) continue;
                if (frame.pos == 0) {
                    uint8_t low = frame.hdr[5];
                    if (value == 4 && gVscShim.pendingVoice && low == gVscShim.pendingVoice) {
                        low = low == 0x3d ? 0x28 : 0x29;
                        gVscShim.pendingVoice = 0;
                    }
                    filtered[filtLen++] = low;
                }
            }
            filtered[filtLen++] = value;
        }
        if (deliverToTty && filtLen) {
            // A short TTY receive leaves the suffix queued, in wire order.
            (void)gVscShim.enqueueRx(filtered, filtLen);
            gVscShim.drainRx(deliverShimRx);
        }
        return true;
    };

    auto ibsEnsureAwake = [&]() -> bool {
        for (unsigned attempt = 0; attempt < 2u && ibsAsleep; ++attempt) {
            const uint8_t wake = kIbsWakeInd;
            (void)tb_bt_geni_write_ignore_cts(&gGeni, &wake, 1u);
            const uint64_t dl = nowNs() + 25000000ull; /* 25 ms */
            while (nowNs() < dl && ibsAsleep) {
                if (!processUartRx(true)) delayUs(200);
            }
        }
        if (!ibsAsleep) return true;
        if (++ibsWakeTimeouts == 1u || ibsWakeTimeouts % 100u == 0u)
            btprintf("IBS wake ACK timeout (%u), HCI frame remains queued\n", ibsWakeTimeouts);
        return false;
    };

    // TTY events wake us, but GENI RX has no interrupt. Bound quiet-link
    // input latency while keeping the closed port on its low-power tier.
    uint32_t idleTicks = 0;
    for (;;) {
        // Sample before inspecting queues. A kick during the poll must also
        // invalidate the wait, including a close/reopen or a new TX command.
        const uint64_t ticket = __atomic_load_n(&gBtIdleEvent, __ATOMIC_ACQUIRE);
        bool busy = false;
        const bool active = qbt_transport_active();
        if (active != wasActive) {
            /* Close out the session that is ending before the shim state is cleared, so a boot log
             * always records what the host asked the radio for and what came back. Without this a
             * reconnect that never happened looks exactly like a reconnect that was never attempted. */
            if (!active) gVscShim.printSummary();
            gVscShim.reset();
            gVscShim.allowLe2mPhy = gCfg.allowLe2mPhy;
            idleTicks = 0;
            btprintf("h4 bridge active=%u ibs_asleep=%u\n", (unsigned)active, (unsigned)ibsAsleep);
            wasActive = active;
        }
        if (processUartRx(active)) busy = true;
        if (active) {
            gVscShim.drainRx(deliverShimRx);
            for (unsigned frames = 0; frames < 8u; ++frames) {
                const int action = gVscShim.pullFrame(qbt_transport_tx_take);
                if (action == 2) {
                    gVscShim.drainRx(deliverShimRx);
                    busy = true;
                    continue;
                }
                if (action == 1) {
                    if (!ibsEnsureAwake()) break;
                    const int wrc = tb_bt_geni_write(&gGeni, gVscShim.txBuf, (uint32_t)gVscShim.txHave);
                    if (!gVscShim.txStreamChunk && gVscShim.txBuf[0] == 0x01 && gVscShim.txHave >= 4) {
                        const uint16_t op = uint16_t(gVscShim.txBuf[1]) | (uint16_t(gVscShim.txBuf[2]) << 8);
                        if (Tb520fuBtVscShim::isConnectionCommand(op))
                            btprintf("hci connect opcode=0x%04x uart_result=%d\n", op, wrc);
                    }
                    gVscShim.consumeForwarded();
                    busy = true;
                    continue;
                }
                break;
            }
            if (processUartRx(true)) busy = true;
            gVscShim.drainRx(deliverShimRx);
        }
        if (busy) {
            idleTicks = 0;
        } else {
            if (idleTicks < 400u) ++idleTicks;
            /* bluetoothd keeps /dev/cu.BLTH open for the whole uptime, so the end-of-session summary
             * never fires on its own. Repeat it on a slow timer instead: the first line after boot is
             * the one that says whether a reconnect was attempted at all. */
            if (active && nowNs() >= summaryDueNs) {
                summaryDueNs = nowNs() + 60000000000ull; /* 60 s */
                gVscShim.printSummary();
            }
            const uint32_t sleepMs = !active ? 100u : idleTicks < 40u ? 1u :
                                      idleTicks < 400u ? 4u : 16u;
            btIdleWait(ticket, sleepMs);
        }
    }
}

}  // namespace


extern "C" void tb520fu_bluetooth_probe(void)
{
    readConfig();
    if (!gCfg.level) {
        printf("TB520FU BT: not requested (add bt=1..4)\n");
        return;
    }
    if (gCfg.speed && gCfg.speed != TB_BT_INIT_SPEED) {
        TbBtClockPlan fast = {};
        if (tb_bt_clock_plan(gCfg.speed, &fast)) {
            printf("TB520FU BT: bt-speed=%u has no exact clock plan; using 3200000\n", (unsigned)gCfg.speed);
            gCfg.speed = TB_BT_MAX_SPEED;
        }
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(btWorker, nullptr, &thread) != KERN_SUCCESS) {
        printf("TB520FU BT: worker spawn failed\n");
        return;
    }
    thread_deallocate(thread);
    printf("TB520FU BT: worker started (bt=%u max-speed=%u)\n", (unsigned)gCfg.level, (unsigned)gCfg.speed);
}
