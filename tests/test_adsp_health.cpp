// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb520fuAudio/AdspHealth.h"
#include "../package/Tb520fuAudio/QcomSmp2p.h"
#include <assert.h>
#include <stdio.h>

int main()
{
    using namespace lapis_adsp;
    uint32_t local[QCOM_SMP2P_ITEM_BYTES / 4], remote[QCOM_SMP2P_ITEM_BYTES / 4];
    QcomSmp2p apps{}, dsp{};
    qcom_smp2p_init_out(&apps, local, 0, 2);
    qcom_smp2p_init_out(&dsp, remote, 2, 0);
    apps.in = remote;
    const int entry = qcom_smp2p_add_entry(&dsp, "slave-kernel");
    assert(entry >= 0);
    uint32_t slave, changed;
    auto deliver = [&](uint32_t bits) {
        qcom_smp2p_update(&dsp, entry, UINT32_MAX, bits);
        qcom_smp2p_service(&apps, "slave-kernel", &slave, &changed);
        assert(slave == bits);
    };
    deliver(2);
    assert(observe(Starting, slave, false, true, false) == Starting);
    assert(observe(Starting, slave, true, false, false) == Starting);
    Health state = observe(Starting, slave, true, true, false);
    assert(state == Ready && !failed(state));
    deliver(6); // ordinary handover
    assert(observe(state, slave, true, true, false) == Ready);
    assert(observe(state, slave, true, true, true) == Broken);
    deliver(7); // ready and handover remain asserted during a runtime fatal
    assert(changed == kFatal);
    state = observe(state, slave, true, true, false);
    assert(state == Fatal && failed(state));
    deliver(7);
    assert(!changed && observe(state, slave, true, true, false) == Fatal);
    deliver(2); // no implicit reuse of an old transport generation
    assert(observe(state, slave, true, true, false) == Fatal);
    assert(observe(Broken, slave, true, true, false) == Broken);
    assert(observe(Failed, slave, true, true, false) == Failed);
    puts("ADSP SMP2P and transport health tests passed");
}
