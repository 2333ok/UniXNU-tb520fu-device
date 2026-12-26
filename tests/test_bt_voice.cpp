// Exercise the macOS legacy voice link -> enhanced HCI conversion.
#include <cassert>
#include <cstdio>
#include "../package/Tb520fuBluetooth/Tb520fuBluetoothHciShim.h"

int main() {
    Tb520fuBtVscShim s{};
    s.reset();
    auto setup = [&](bool accept, unsigned codec, unsigned rate, uint8_t voice = 0x60) {
        const unsigned link = accept ? 6 : 2;
        s.txBuf[3] = link + 15;
        s.txBuf[4] = 7;
        auto e = s.txBuf + 4 + link;
        e[10] = voice;
        e[12] = 2;
        e[13] = 0x38;
        s.enhanceScoCmd(accept ? 0x429 : 0x428);
        assert(s.txBuf[1] == (accept ? 0x3e : 0x3d));
        assert(s.txHave == link + 61 && s.txNeed == s.txHave);
        assert(e[8] == codec && e[13] == codec && e[30] == 4);
        assert((e[22] | unsigned(e[23]) << 8) == rate);
        assert(!e[48] && !e[49] && e[54] == 0x38 && e[56] == 2);
    };
    setup(false, 2, 16000);
    const uint8_t wbs[] = {7,4,1,7,0};
    assert(s.handleVsc(0xfdd0, wbs, sizeof(wbs)));
    setup(false, 5, 32000);
    const uint8_t disconnect[] = {4,5,4,0,7,0,0x13};
    s.noteEvent(disconnect, sizeof(disconnect));
    setup(false, 2, 16000);
    assert(s.handleVsc(0xfd02, wbs+2, 1));
    setup(true, 5, 32000);
    s.reset();
    setup(true, 2, 16000);

    // macOS 27.3 uses the five-byte BD_VSC_ENA_WBS with transparent air coding.
    const uint8_t enable[5] = {1};
    const uint8_t disable[5] = {};
    auto command = [&](unsigned op, const uint8_t *args, unsigned len, int status) {
        s.rxHead = s.rxLen = 0;
        assert(s.handleVsc(op, args, len));
        assert(s.rxLen == 7 && s.rxBuf[6] == status);
    };
    command(0xfc7e, enable, 5, 0x12);
    command(0xfd02, enable, 0, 0x12);
    command(0xfd02, enable, 4, 0x12);
    assert(!s.bcmWideband);
    command(0xfd02, enable, 5, 0);
    setup(false, 5, 32000, 0x63);
    setup(true, 5, 32000, 0x63);
    command(0xfd02, disable, 5, 0);
    setup(false, 2, 16000);
}
