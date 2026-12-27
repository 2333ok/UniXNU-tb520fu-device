#!/usr/bin/env python3
"""Build weak fallback archive for optional ArmCpu static-kernel hooks."""
import os
import json
from pathlib import Path
import subprocess
import sys

# Adapted from UniXNU-tb710fu@4c507c1 build-tb710fu-armcpu.py.
# Use the pinned upstream compile command on a generated copy only.
def standby(tree):
    out = tree / 'build/armcpu'
    src = tree / 'drivers/ArmCpu/ArmCpu.cpp'
    text = src.read_text()
    patches = (
        # GICv3 LPIs (INTID >= 8192, e.g. WCN7850 PCIe MSIs) also require EOIR1
        # after reading IAR1 so active priority drops and does not block timer/wake IRQs.
        ('  if (id < 1020) { __asm__ volatile ("msr icc_eoir1_el1, %0\\n\\tisb" :: "r" (id) : "memory"); }',
         '  if (id < 1020 || id >= 8192) { __asm__ volatile ("msr icc_eoir1_el1, %0\\n\\tisb" :: "r" (id) : "memory"); }'),
        # Allow board->should_wake timer ticks (20 ms / 50 Hz) to arm sleep even when
        # wake_spi_count == 0 and gSleepWakeAfterS == 0. Matches Tb710fuWakeFilter's
        # 2-sample 20 ms debounce contract so quick power-button taps are never missed.
        ('  if (!armcpu_sleep_armed (keep) && wakeAt == ARMCPU_SLEEP_NEVER) {\n'
         '    st.unarmed = st.unarmed + 1;\n'
         '    st.last_reason = ArmcpuWakeNone;\n'
         '    st.phase = 5;\n'
         '    return;\n'
         '  }\n'
         '  const uint64_t tickTicks = board != nullptr && board->tick != nullptr && board->tick_s != 0 ? uint64_t (board->tick_s) * gCounterHz : 0;',
         '  const uint64_t tickTicks = board && board->should_wake ? gCounterHz / 50u : 0;\n'
         '  if (!armcpu_sleep_armed (keep) && wakeAt == ARMCPU_SLEEP_NEVER && tickTicks == 0) {\n'
         '    st.unarmed = st.unarmed + 1;\n'
         '    st.last_reason = ArmcpuWakeNone;\n'
         '    st.phase = 5;\n'
         '    return;\n'
         '  }'),
        ('        board->tick ();',
         '        if (board->should_wake (kVirtualTimerPpi)) { reason = ArmcpuWakeSource; }'),
        ('      if (event == ArmcpuTimerWake) {',
         '      if (reason == ArmcpuWakeSource) { break; }\n'
         '      if (event == ArmcpuTimerWake) {'),
        # Let stray PCIe/Wi-Fi LPIs (INTID >= 8192) be acknowledged & counted in the
        # storm detector instead of immediately aborting sleep on the first beacon.
        ('    if (intid >= 1020) { continue; }',
         '    if (intid >= 1020 && intid < 8192) { continue; }'),
        ('      if (armcpu_sleep_armed (keep) || wakeAt != ARMCPU_SLEEP_NEVER) { continue; }',
         '      if (armcpu_sleep_armed (keep) || wakeAt != ARMCPU_SLEEP_NEVER || tickTicks != 0) { continue; }'),
        # Never index the legacy SPI bitmap with a PCIe LPI.
        ('if (intid >= 32 && (keep[intid / 32]', 'if (intid >= 32 && intid < 1020 && (keep[intid / 32]'),
    )
    for before, after in patches:
        if text.count(before) != 1:
            raise SystemExit('ArmCpu sleep anchor changed: ' + before[:80])
        text = text.replace(before, after)
    generated = out / 'LapisArmCpu.cpp'
    # Same non-destructive GIC pending read as sleepDeepFinish. No IAR or IPCC clear.
    text += """
extern "C" int lapis_ipcc_pending (void)
{
  constexpr unsigned id = 32 + 229;
  if (!gDist || !armcpu_gic_ready || !__atomic_load_n (&gSpiRoutes[id], __ATOMIC_ACQUIRE)) return -1;
  return (read32 (gDist, 0x200 + 4 * (id / 32)) >> (id % 32)) & 1U;
}
"""
    generated.write_text(text)
    cmd = json.loads((out / 'compile-command.json').read_text())
    cmd[cmd.index(str(src))] = str(generated)
    obj = out / 'ArmCpu.o'
    if cmd[cmd.index('-o')+1] != str(obj):
        raise SystemExit('Unexpected ArmCpu object')
    recipe = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    record = json.loads(recipe.read_text().strip().rstrip(','))
    subprocess.run(cmd + ['-I', str(src.parent), '-Wno-missing-designated-field-initializers', '-Wno-unused-but-set-global'], cwd=record['directory'], check=True)
    subprocess.run(['xcrun','ar','rcs',out / 'libArmCpu.a',obj], check=True)


def main():
    device = Path(os.environ['UNIXNU_DEVICE'])
    tree = Path(os.environ.get('UNIXNU_TREE', Path.cwd()))
    standby(tree.resolve())
    arch = os.environ.get('UNIXNU_XNU_ARCH', 'arm64e')
    ios_ver = os.environ.get('UNIXNU_IOS_VERSION', '27.0')
    src = device / 'package/ArmCpuWeakDefaults.c'
    out_dir = tree / 'build/tb520fu-armcpu-weak'
    out_dir.mkdir(parents=True, exist_ok=True)
    obj = out_dir / 'ArmCpuWeakDefaults.o'
    arc = out_dir / 'libTb520fuArmCpuWeak.a'
    subprocess.run([
        'xcrun', '--sdk', 'iphoneos', 'clang',
        '-target', f'{arch}-apple-ios{ios_ver}',
        '-mkernel', '-O2', '-Wall', '-Werror',
        '-c', str(src), '-o', str(obj),
    ], check=True)
    arc.unlink(missing_ok=True)
    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(arc), str(obj)], check=True)
    print(f'== wrote {arc}')

if __name__ == '__main__':
    sys.exit(main())
