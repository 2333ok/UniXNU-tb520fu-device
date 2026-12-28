"""Verify TB520FU (lapis, SM8650) Iris33 VPU hardware nodes against live.dtb."""
import subprocess
import sys


def read(path, name, fmt='x'):
    raw = subprocess.check_output(['fdtget', '-t', fmt, sys.argv[1], path, name], text=True)
    return raw.strip() if fmt == 's' else [int(cell, 16) for cell in raw.split()]


def check(path, name, expected):
    actual = read(path, name, 's' if isinstance(expected, str) else 'x')
    if actual != expected:
        raise SystemExit(f"Unexpected {name} at {path}: got {actual!r}, expected {expected!r}")


dtb = sys.argv[1]
vidc = '/soc/qcom,vidc@aa00000'
videocc = '/soc/clock-controller@aaf0000'
smmu = '/soc/apps-smmu@15000000'
region = '/reserved-memory/video_region@9bb00000'
cmd_db = '/reserved-memory/aop_cmd_db_region@81c60000'

check(region, 'reg', [0x0, 0x9bb00000, 0x0, 0x800000])
check(cmd_db, 'reg', [0x0, 0x81c60000, 0x0, 0x20000])

check(videocc, 'reg', [0x0aaf0000, 0x10000])
check('/soc/qcom,gdsc@aaf804c', 'regulator-name', 'video_cc_mvs0c_gdsc')
check('/soc/qcom,gdsc@aaf80a4', 'regulator-name', 'video_cc_mvs0_gdsc')

check(vidc, 'compatible', 'qcom,sm8650-vidc-v2')
check(vidc, 'status', 'okay')
check(vidc, 'reg', [0x0aa00000, 0xf0000])
check(vidc, 'interrupts', [0x0, 174, 0x4])
check(vidc, 'memory-region', read(region, 'phandle'))

smmu_ph = read(smmu, 'phandle')
check(vidc + '/non_secure_cb', 'iommus', smmu_ph + [0x1940, 0x0])
check(vidc + '/non_secure_cb', 'qcom,iommu-dma-addr-pool', [0x25800000, 0xba800000])
check(vidc + '/non_secure_pixel_cb', 'iommus', smmu_ph + [0x1947, 0x0])
check(vidc + '/non_secure_pixel_cb', 'qcom,iommu-dma-addr-pool', [0x00100000, 0xdff00000])
check(vidc + '/secure_non_pixel_cb', 'qcom,iommu-dma-addr-pool', [0x01000000, 0x24800000])

actlr = read(smmu, 'qcom,actlr')
triples = {(actlr[i], actlr[i + 1]): actlr[i + 2] for i in range(0, len(actlr), 3)}
for sid in (0x1940, 0x1947):
    if triples.get((sid, 0)) != 0x103:
        raise SystemExit(f"Unexpected ACTLR for SID {sid:#x}: {triples.get((sid, 0))}")

intrs = read(smmu, 'interrupts')
cb_intids = [32 + intrs[i + 1] for i in range(3, len(intrs), 3)]
expected_cb_intids = [
    129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144,
    145, 146, 147, 148, 149, 150, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222,
    223, 224, 347, 348, 349, 350, 351, 352, 353, 354, 355, 356, 357, 358, 359, 360,
    361, 362, 363, 364, 365, 366, 367, 368, 369, 370, 371, 372, 373, 374, 375, 376,
    377, 427, 428, 429, 430, 431, 432, 433, 434, 435, 436, 437, 438, 439, 440, 441,
    450, 451, 444, 453, 738, 455, 456, 457, 721, 722, 723, 724, 725, 726, 727, 728,
]
if cb_intids != expected_cb_intids:
    raise SystemExit(f"apps-smmu CB INTIDs mismatch: count={len(cb_intids)}")

print('lapis Iris33 VPU, VideoCC, carveout, SIDs, ACTLR and 96 SMMU CB INTIDs verified')
