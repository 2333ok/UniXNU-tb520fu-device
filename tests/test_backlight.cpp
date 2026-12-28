// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstring>
#include "../package/Tb520fuBacklight/Level.h"
using namespace lapis_bl;

struct Fake {
    Dac value;
    unsigned failures = 0, writes = 0;
    bool read(Dac &v) { v = value; return true; }
    bool setVerified(Dac v) {
        value = v;
        return ++writes > failures;
    }
};

int main()
{
    assert(!swapLevel(0) && !swapLevel(UINT64_MAX));
    assert(!swapLevel(0x7ff0000000000000ull) && !swapLevel(0x7ff8000000000000ull));
    assert(!swapLevel(0xbff0000000000000ull));
    assert(swapLevel(1) == minimum);
    for (unsigned i = 1; i <= 6000; ++i) {
        double nits = i / 10.0;
        uint64_t bits;
        memcpy(&bits, &nits, sizeof(bits));
        unsigned expect = (i * maximum + 2500) / 5000;
        unsigned got = swapLevel(bits);
        assert(got >= minimum && got <= maximum);
        if (expect < minimum) expect = minimum;
        if (expect > maximum) expect = maximum;
        assert(got <= expect + 1 && expect <= got + 1);
    }

    Fake pair[] = {{{0xa2, 73}}, {{0x42, 73}}};
    unsigned level = 0;
    assert(apply(pair, 0, level) == Result::ok && level == 586);
    assert(!pair[0].writes && !pair[1].writes);
    pair[1].failures = 1;
    assert(apply(pair, 900, level) == Result::reverted);
    assert(pair[0].value.level() == 586 && pair[1].value.level() == 586);
    assert(apply(pair, maximum, level) == Result::ok && level == maximum);
    assert(pair[0].value.lo == 0xa7 && pair[1].value.lo == 0x47);
    pair[1].value.hi--;
    assert(apply(pair, 80, level) == Result::unavailable);
    assert(pair[0].writes == 3 && pair[1].writes == 3);
    pair[1].value.hi++;
    assert(apply(pair, 0, level, true) == Result::ok && !level);
    assert(apply(pair, 0, level) == Result::unavailable);
    assert(apply(pair, 586, level, true) == Result::ok && level==586);
    pair[0].failures = pair[0].writes + 2;
    assert(apply(pair, 80, level) == Result::uncertain);
}
