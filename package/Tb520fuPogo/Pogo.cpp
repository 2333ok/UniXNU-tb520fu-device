// SPDX-License-Identifier: BSD-2-Clause-Patent
// GENI FIFO and half-duplex timing adapted from UniXNU-tb710fu@4c507c1
// Tb710fuPogo.h and Tb710fuGeni.h. Pinout: lapis live.dts lenovo_kb.
#include "../Tb520fuHid/Hid.h"
#include <IOKit/IODeviceMemory.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include "Protocol.h"
#include "../Tb520fuA750/QcomRpmh.h"

namespace {
using namespace lapis_pogo;

struct Region {
    IOMemoryMap *mapping = nullptr;
    uintptr_t va = 0;
    ~Region() { if (mapping) mapping->release(); }

    bool map(uint64_t addr, unsigned size = 4096)
    {
        auto *mem = IODeviceMemory::withRange(addr, size);
        if (!mem) return false;
        mapping = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
        mem->release();
        if (mapping) va = mapping->getVirtualAddress();
        return va != 0;
    }

    uint32_t read(unsigned offset) const
    {
        return *reinterpret_cast<volatile uint32_t *>(va + offset);
    }

    void write(unsigned offset, uint32_t value)
    {
        *reinterpret_cast<volatile uint32_t *>(va + offset) = value;
        __asm__ volatile("dmb osh" ::: "memory");
    }

    bool pin(unsigned gpio, uint32_t cfg)
    {
        if (!map(0xf100000ull + gpio * 4096)) return false;
        // pinctrl-msm: select AP ownership only where EGPIO_PRESENT is set.
        if (read(0) & (1u << 11)) cfg |= 1u << 12;
        if (cfg & (1u << 9)) write(4, 0);
        write(0, cfg);
        return true;
    }
};

bool clocks()
{
    Region gcc;
    if (!gcc.map(0x100000, 0x53000)) return false;
    gcc.write(0x52020, gcc.read(0x52020) | 1);
    unsigned i = 0;
    while ((gcc.read(0) & 0xc0000000) != 0xc0000000) {
        if (++i == 20000) return false;
        IODelay(1);
    }
    // gcc-sm8650: wrap2 core, AHBs, core2x and S2. Only S2 leaves DFS.
    gcc.write(0x52010, gcc.read(0x52010) | 0x4f);
    constexpr unsigned cmd = 0x1e280;
    gcc.write(cmd + 20, gcc.read(cmd + 20) & ~1u);
    // GPLL0 even (300 MHz) * 768 / 15625 = 921600 * 16.
    gcc.write(cmd + 8, 768);
    gcc.write(cmd + 12, ~(15625u - 768) & 0xffff);
    gcc.write(cmd + 16, ~15625u & 0xffff);
    gcc.write(cmd + 4, (gcc.read(cmd + 4) & ~0x1037ffu) | 0x2601);
    gcc.write(cmd, gcc.read(cmd) | 1);
    constexpr unsigned branches[] = {0x23294, 0x23290, 0x2328c, 0x232a4, 0x1e274};
    for (i = 0; i < 25; ++i) {
        bool on = !(gcc.read(cmd) & 1);
        for (unsigned reg : branches) on &= !(gcc.read(reg) >> 31);
        if (on) return true;
        IOSleep(1);
    }
    return false;
}

struct Uart {
    enum : uint32_t {
        UART_LOOPBACK_CFG = 0x22Cu,
        UART_IO_MACRO_CTRL = 0x240u,
        UART_TX_TRANS_CFG = 0x25Cu,
        UART_TX_WORD_LEN = 0x268u,
        UART_TX_STOP_LEN = 0x26Cu,
        UART_TX_TRANS_LEN = 0x270u,
        UART_RX_TRANS_CFG = 0x280u,
        UART_RX_WORD_LEN = 0x28Cu,
        UART_RX_STALE_CNT = 0x294u,
        UART_TX_PARITY_CFG = 0x2A4u,
        UART_RX_PARITY_CFG = 0x2A8u,
        UART_MANUAL_RFR = 0x2ACu,
        S_CMD0 = 0x630u,
        S_CMD_CTRL = 0x634u,
        PACK_4X8_LSB_CFG0 = 0x0004380Eu,
        PACK_4X8_LSB_CFG1 = 0x000C3E0Eu,
        UART_CTS_MASK = (1u << 1),
        UART_START_TX = (1u << 27),
        UART_START_READ = (1u << 27),
        S_STATUS_ACTIVE = (1u << 12),
        M_TX_ERR_BITS = 0x3Eu,
        S_RX_ERR_BITS = 0x2Eu,
        FORCE_DEFAULT = 0x20u,
        OUTPUT_CTRL = 0x24u,
        CGC_CTRL = 0x28u,
        STATUS = 0x40u,
        SER_M_CLK_CFG = 0x48u,
        SER_S_CLK_CFG = 0x4Cu,
        FW_REVISION_RO = 0x68u,
        CLK_SEL = 0x7Cu,
        GSI_EVENT_EN = 0xE18u,
        IRQ_EN = 0xE1Cu,
        DMA_GENERAL_CFG = 0xE30u,
        BYTE_GRAN = 0x254u,
        DMA_MODE_EN = 0x258u,
        TX_PACKING_CFG0 = 0x260u,
        TX_PACKING_CFG1 = 0x264u,
        RX_PACKING_CFG0 = 0x284u,
        RX_PACKING_CFG1 = 0x288u,
        M_CMD0 = 0x600u,
        M_CMD_CTRL = 0x604u,
        M_IRQ_STATUS = 0x610u,
        M_IRQ_EN = 0x614u,
        M_IRQ_CLEAR = 0x618u,
        S_IRQ_STATUS = 0x640u,
        S_IRQ_EN = 0x644u,
        S_IRQ_CLEAR = 0x648u,
        TX_FIFO = 0x700u,
        RX_FIFO = 0x780u,
        RX_FIFO_STATUS = 0x804u,
        TX_WATERMARK = 0x80Cu,
        RX_WATERMARK = 0x810u,
        RX_RFR_WATERMARK = 0x814u,
        FW_PROTO_SHIFT = 8u,
        FORCE_DEFAULT_BIT = (1u << 0),
        RX_LAST = (1u << 31),
        RX_LAST_VALID_SHIFT = 28u,
        RX_WC_MASK = 0x1FFFFFFu,
        M_CMD_DONE = (1u << 0),
        M_TX_FIFO_WATERMARK = (1u << 30),
    };
    Region tx, rx, plug, power, direction, wake, se;
    uint8_t seq = 0;

    bool init()
    {
        if (!clocks() || !se.map(0x888000, 0x4000)) return false;
        if (((se.read(FW_REVISION_RO) >> FW_PROTO_SHIFT) & 255) != 2) return false;
        if (!plug.pin(198, 0) || !wake.pin(171, 0) || !power.pin(173, 512) ||
            !direction.pin(119, 512) || !tx.pin(10, 7) || !rx.pin(11, 4)) return false;
        IOSleep(30); // power-off interval before first attach
        return true;
    }

    bool attached() const { return !(plug.read(4) & 1); }

    void abortCommand(bool master)
    {
        const unsigned reg = master ? M_CMD_CTRL : S_CMD_CTRL;
        se.write(reg, 2);
        for (unsigned i = 0; i < 2000 && (se.read(reg) & 2); ++i) IODelay(1);
        se.write(FORCE_DEFAULT, 1);
        se.write(S_IRQ_CLEAR, ~0u);
        se.write(M_IRQ_CLEAR, ~0u);
    }

    // Open RFR on the secondary sequencer while receiving.
    void arm() { se.write(S_CMD0, UART_START_READ | (1u << 7)); }

    void configure()
    {
        abortCommand(false);
        abortCommand(true);
        se.write(GSI_EVENT_EN, 0u);
        se.write(IRQ_EN, 0u);
        se.write(M_IRQ_CLEAR, 0xFFFFFFFFu);
        se.write(S_IRQ_CLEAR, 0xFFFFFFFFu);
        se.write(CGC_CTRL, se.read(CGC_CTRL) | 0x7Fu);
        se.write(DMA_GENERAL_CFG, se.read(DMA_GENERAL_CFG) | 0x0Fu);
        se.write(OUTPUT_CTRL, 0x7Fu);
        se.write(FORCE_DEFAULT, FORCE_DEFAULT_BIT);
        se.write(DMA_MODE_EN, 0u);
        se.write(CLK_SEL, 0u);

        se.write(TX_PACKING_CFG0, PACK_4X8_LSB_CFG0);
        se.write(TX_PACKING_CFG1, PACK_4X8_LSB_CFG1);
        se.write(RX_PACKING_CFG0, PACK_4X8_LSB_CFG0);
        se.write(RX_PACKING_CFG1, PACK_4X8_LSB_CFG1);
        se.write(BYTE_GRAN, 0u);

        se.write(UART_IO_MACRO_CTRL, 0x431c); // route IO2/3 to TX/RX
        se.write(UART_MANUAL_RFR, 0x80000001u); // manual ready on lapis
        se.write(UART_LOOPBACK_CFG, 0u);
        se.write(UART_TX_TRANS_CFG, UART_CTS_MASK);
        se.write(UART_RX_TRANS_CFG, 0u);
        se.write(UART_TX_PARITY_CFG, 0u);
        se.write(UART_RX_PARITY_CFG, 0u);
        se.write(UART_TX_WORD_LEN, 8u);
        se.write(UART_RX_WORD_LEN, 8u);
        se.write(UART_TX_STOP_LEN, 0u);
        se.write(UART_RX_STALE_CNT, 160u);

        se.write(SER_M_CLK_CFG, (1u << 4) | 1u);
        se.write(SER_S_CLK_CFG, (1u << 4) | 1u);
        se.write(RX_WATERMARK, 2u);
        se.write(TX_WATERMARK, 2u);
        se.write(RX_RFR_WATERMARK, 8u);
        se.write(M_IRQ_EN, 0x4C00003Fu);
        se.write(S_IRQ_EN, 0x0C00003Fu);

        const uint32_t words = se.read(RX_FIFO_STATUS) & RX_WC_MASK;
        for (uint32_t i = 0u; i < words && i < 256u; ++i) (void)se.read(RX_FIFO);
        se.write(S_IRQ_CLEAR, 0xFFFFFFFFu);
        se.write(M_IRQ_CLEAR, 0xFFFFFFFFu);

        arm();
    }

    bool waitFor(unsigned mask)
    {
        for (unsigned i = 0; i < 500; ++i) {
            unsigned status = se.read(M_IRQ_STATUS);
            if (status & M_TX_ERR_BITS) break;
            if (status & mask) return true;
            IODelay(2);
        }
        abortCommand(true);
        return false;
    }

    bool send(const uint8_t *bytes, unsigned n)
    {
        direction.write(4, 2);
        IODelay(450);
        bool ok = true;
        for (unsigned i = 0; i < n && ok; ++i) {
            se.write(M_IRQ_CLEAR, ~0u);
            se.write(UART_TX_TRANS_LEN, 1);
            se.write(M_CMD0, UART_START_TX);
            ok = waitFor(M_TX_FIFO_WATERMARK);
            if (!ok) break;
            se.write(TX_FIFO, bytes[i]);
            se.write(M_IRQ_CLEAR, M_TX_FIFO_WATERMARK);
            ok = waitFor(M_CMD_DONE);
        }
        IODelay(n * 11 + 500);
        direction.write(4, 0);
        return ok;
    }

    void enable(bool withWake)
    {
        constexpr uint8_t preamble[] = {0x7e,0x7e,0x7e,0x7e};
        constexpr uint8_t commands[][6] = {
            {0x6a,3,0x36,1,0}, {0x6a,3,0x21,1,1}, {0x6a,4,0x33,2,0,0}
        };
        if (withWake) {
            send(preamble, sizeof(preamble));
            IOSleep(20);
        }
        for (auto &cmd : commands) {
            uint8_t frame[32];
            unsigned n = encode(cmd, cmd[1] + 2, ++seq, frame, sizeof(frame));
            if (!send(frame, n)) return;
            IOSleep(5);
        }
    }

    unsigned read(uint8_t (&data)[256])
    {
        unsigned status = se.read(RX_FIFO_STATUS);
        unsigned words = status & RX_WC_MASK;
        if (words > 64) { abortCommand(false); arm(); return 0; }
        unsigned last = (status & RX_LAST) ? (status >> RX_LAST_VALID_SHIFT) & 7 : 0;
        unsigned n = 0;
        for (unsigned i = 0; i < words; ++i) {
            unsigned word = se.read(RX_FIFO);
            for (unsigned j = 0; j < 4; ++j) {
                if (i + 1 == words && last && j >= last) break;
                data[n++] = word >> (8 * j);
            }
        }
        unsigned irq = se.read(S_IRQ_STATUS);
        if (irq) se.write(S_IRQ_CLEAR, irq);
        if (irq & S_RX_ERR_BITS) abortCommand(false);
        if (!(se.read(STATUS) & S_STATUS_ACTIVE)) arm();
        return n;
    }
};

// Separate reports keep the Pogo keyboard independent of the SPMI hotkeys.
struct KeyboardProfile {
    static constexpr auto name = "Tb520fuKeyboard";
    static constexpr unsigned productID = 3, reportBytes = 9;
    inline static constexpr uint8_t desc[] = {
        0x05,1, 0x09,6, 0xa1,1, 0x05,7, 0x19,0xe0, 0x29,0xe7,
        0x15,0, 0x25,1, 0x75,1, 0x95,8, 0x81,2,
        0x75,8, 0x95,1, 0x81,1, 0x19,0, 0x29,0x65, 0x25,0x65, 0x95,6, 0x81,0,
        0x05,0x0c, 0x09,1, 0xa1,2, 0x09,0xe2, 0x09,0xea, 0x09,0xe9, 0x09,0x70, 0x09,0x6f,
        0x25,1, 0x75,1, 0x95,5, 0x81,2, 0x75,3, 0x95,1, 0x81,3, 0xc0, 0xc0
    };
    static const uint8_t *descriptor() { return desc; }
    static unsigned descriptorBytes() { return sizeof(desc); }
    static void configure(IOService *device)
    {
        device->setProperty("Product", "Lenovo Pogo Keyboard");
        device->setProperty("Transport", "UART");
        device->setProperty("PrimaryUsagePage", 1, 32);
        device->setProperty("PrimaryUsage", 6, 32);
    }
};

struct PadProfile {
    static constexpr auto name = "Tb520fuTouchpad";
    static constexpr unsigned productID = 4, reportBytes = sizeof(Mouse);
    inline static constexpr uint8_t desc[] = {
        0x05,1, 0x09,2, 0xa1,1, 0x09,1, 0xa1,0,
        0x05,9, 0x19,1, 0x29,2, 0x15,0, 0x25,1, 0x75,1, 0x95,2, 0x81,2,
        0x75,6, 0x95,1, 0x81,3, 0x05,1, 0x09,0x30, 0x09,0x31, 0x09,0x38,
        0x15,0x81, 0x25,0x7f, 0x75,8, 0x95,3, 0x81,6, 0xc0,0xc0
    };
    static const uint8_t *descriptor() { return desc; }
    static unsigned descriptorBytes() { return sizeof(desc); }
    static void configure(IOService *device)
    {
        device->setProperty("Product", "Lenovo Pogo Touchpad");
        device->setProperty("Transport", "UART");
        device->setProperty("PrimaryUsagePage", 1, 32);
        device->setProperty("PrimaryUsage", 2, 32);
    }
};

struct Input {
    Decoder decoder;
    Keyboard keyboard;
    Pad pad;
    uint8_t buttons, last[9];

    void mouse(Mouse m)
    {
        if (m.buttons == buttons && !m.x && !m.y && !m.wheel) return;
        if (Tb520fuHid<PadProfile>::submit(reinterpret_cast<uint8_t *>(&m), sizeof(m)) == kIOReturnSuccess)
            buttons = m.buttons;
    }

    void flush(uint64_t now)
    {
        if (pad.tapPendingBtn && now >= pad.tapReleaseNs) pad.tapPendingBtn = 0;
        uint8_t b = pad.physClickIsRight ? 2 : pad.btnCommitted;
        mouse({b ? b : pad.tapPendingBtn, 0, 0, 0});
        uint8_t report[9];
        keyboard.report(report);
        if (memcmp(last, report, sizeof(last)) &&
            Tb520fuHid<KeyboardProfile>::submit(report, sizeof(report)) == kIOReturnSuccess)
            memcpy(last, report, sizeof(last));
    }

    void receive(const uint8_t *p, unsigned n, uint64_t now)
    {
        if ((p[0] == 0x11 && (n == 9 || n == 10)) ||
            (p[0] == 0x12 && (n == 4 || n == 6))) {
            keyboard.update(p, n);
            if (keyboard.disabled) pad = {};
        } else if (p[0] == 0x13 && !keyboard.disabled && n >= 3 && n <= 23 &&
                   (n - 3) % 5 == 0 && p[1] == n - 2) {
            mouse(pad.update(p, now));
        }
        flush(now);
    }
};

// live.dts pm_humu_l1 is always-on, fixed 1.8 V. Do not use TB710FU's
// ldob8 vote: lapis routes that rail to SDHC and has a different limit.
bool enableIo()
{
    Region db, rsc;
    constexpr unsigned bytes = 0x20000, tcs = 1, base = 0xd00;
    if (!db.map(0x81c60000, bytes) || !rsc.map(0x17a20000, 0x10000)) return false;
    auto *copy = static_cast<uint32_t *>(IOMallocData(bytes));
    if (!copy) return false;
    for (unsigned i = 0; i < bytes / 4; ++i) copy[i] = db.read(i * 4);
    QcomRpmhResource rail{};
    int rc = qcom_cmd_db_find(reinterpret_cast<uint8_t *>(copy), bytes, "ldob1", &rail);
    IOFreeData(copy, bytes);
    if (rc || !rail.address) return false;

    // DRV2 has three active TCS. GPU owns 0, CDC uses 2.
    auto l = qcom_rsc_layout(rsc.read(0));
    const unsigned slot = base + tcs * l.tcs_stride;
    constexpr unsigned bit = 1u << tcs;
    unsigned wait = rsc.read(slot + l.wait_for_cmpl);
    if (rsc.read(slot + l.status) != 1 || rsc.read(slot + l.control) ||
        rsc.read(slot + l.cmd_enable) || (rsc.read(base + l.irq_status) & bit)) return false;
    const uint32_t addresses[] = {rail.address + 8, rail.address, rail.address + 4};
    const uint32_t values[] = {7, 1800, 1};
    QcomRpmhWrite writes[15];
    unsigned n = qcom_rpmh_active_request(&l, tcs, addresses, values, 3, writes, 15);
    if (!n) return false;
    unsigned irq = rsc.read(base);
    rsc.write(base, irq | bit);
    for (unsigned i = 0; i < n; ++i) rsc.write(base + writes[i].offset, writes[i].value);
    unsigned elapsed = 0;
    for (; elapsed < 20000 && !(rsc.read(base + l.irq_status) & bit); elapsed += 10) IODelay(10);
    constexpr uint32_t response = (1u << 16) | (1u << 8);
    bool completed = true;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned status = rsc.read(slot + l.cmd_data + 4 + i * l.cmd_stride);
        completed &= (status & response) == response;
    }
    rsc.write(slot + l.control, 1u << 16);
    n = qcom_rpmh_finish(&l, tcs, writes, 15);
    for (unsigned i = 0; i < n; ++i) rsc.write(base + writes[i].offset, writes[i].value);
    rsc.write(slot + l.wait_for_cmpl, wait);
    if (!(irq & bit)) rsc.write(base, rsc.read(base) & ~bit);
    return elapsed < 20000 && completed;
}

void run()
{
    Uart uart;
    if (!uart.init()) {
        IOLog("TB520FU pogo: QUP2_SE2 unavailable\n");
        return;
    }
    Input input{};
    bool attached = false, started = false, synced = false;
    unsigned retries = 0;
    bool online = false;
    uint64_t retryAt = 0;
    for (;;) {
        IOSleep(attached ? 2 : 40);
        uint64_t now;
        absolutetime_to_nanoseconds(mach_absolute_time(), &now);
        if (attached != uart.attached()) {
            IOSleep(20);
            if (attached == uart.attached()) continue;
            attached = !attached;
            if (!attached) {
                uart.power.write(4, 0);
                input.keyboard = {};
                input.pad = {};
                input.decoder = {};
                input.flush(now);
                IOLog("TB520FU pogo: detached\n");
                continue;
            }
            if (!started) {
                if (!Tb520fuHid<KeyboardProfile>::start() || !Tb520fuHid<PadProfile>::start()) return;
                started = true;
            }
            uart.configure();
            uart.power.write(4, 2);
            IOSleep(180);
            synced = false;
            retries = 0;
            online = false;
            uart.enable(true);
            retryAt = now + 1500000000ull;
        }
        if (!attached) {
            if (started) input.flush(now);
            continue;
        }
        uint8_t data[256], payload[128];
        unsigned count = uart.read(data);
        for (unsigned i = 0; i < count; ++i) {
            unsigned n = input.decoder.push(data[i], payload);
            if (!n || payload[0] == 0x6a) continue; // discard local echo
            if (!online) {
                online = true;
                IOLog("TB520FU pogo: uplink ready\n");
            }
            if (!synced && payload[0] == 0x16) {
                synced = true;
                uart.enable(false);
            }
            input.receive(payload, n, now);
        }
        input.flush(now);
        if (!online && retries < 6 && now >= retryAt) {
            ++retries;
            uart.enable(true);
            retryAt = now + 1500000000ull;
        }
    }
}

void worker(void *, wait_result_t)
{
    run();
    thread_terminate(current_thread());
}
} // namespace

extern "C" void tb520fu_pogo_start(void)
{
    // Complete the one-time vote before other services start their workers.
    if (!enableIo()) {
        IOLog("TB520FU pogo: ldob1 unavailable\n");
        return;
    }
    thread_t thread;
    if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
    else
        IOLog("TB520FU pogo: thread creation failed\n");
}
