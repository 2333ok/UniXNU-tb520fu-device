"""Verify the lapis Tianma dual-link NT36532 commands and register ranges."""
import subprocess
import sys


def get(path, key, fmt='x'):
    output = subprocess.check_output(['fdtget', '-t', fmt, sys.argv[1], path, key], text=True)
    return output.strip() if fmt == 's' else [int(x, 16) for x in output.split()]


def check(path, key, exp, fmt='x'):
    val = get(path, key, fmt)
    if exp != val:
        raise SystemExit(f"{key} mismatch on {path}: {val!r}")


panel = "qcom,mdss_dsi_panel_lapis_tianma_nt36532_dsc_3k_video"
if 'msm_drm.dsi_display0=' + panel + ':' not in get('/chosen', 'bootargs', 's'):
    raise SystemExit("unexpected panel")
path = "/soc/qcom,mdss_mdp@ae00000/" + panel
check(path, 'qcom,dsi-supported-dfps-list', [120,144,90,60,30])
check(path, 'qcom,mdss-dsi-pan-fps-update', 'dfps_immediate_porch_mode_vfp', 's')
timing = path + '/qcom,mdss-dsi-display-timings/timing@0'
for name, value in [('panel-width',1472), ('panel-height',1840), ('panel-framerate',120),
                    ('v-front-porch',26), ('v-pulse-width',2), ('v-back-porch',182),
                    ('h-front-porch',139), ('h-back-porch',64), ('h-pulse-width',16)]:
    check(timing, 'qcom,mdss-dsi-' + name, [value])
check(timing, 'qcom,mdss-dsc-slice-width', [736])
check(timing, 'qcom,mdss-dsc-bit-per-pixel', [8])
for i in range(2):
    addr = 0xae94000 + i*8192
    reg = get(f'/soc/qcom,mdss_dsi_ctrl{i}@{addr:x}', 'reg')
    if reg[:2] != [addr,4096] or reg[-2:] != [0xae36000 + i*4096,768]:
        raise SystemExit(f"wrong link {i}")
check('/reserved-memory/splash_region', 'reg', [0,0xd5100000,0,0x2b00000])
for name, mode in [('144hz-90hz-power-on', [0x80,0]), ('others-switch',[0x91,0x40])]:
    key = 'qcom,mdss-dsi-dispparam-pen-' + name
    packets = get(timing, key + '-command', 'bx')
    expected = [(0xff,0x10), (0xf0,0xaa), (0xf1,0x55), (0xf2,0x99),
                (0xb2,mode[0]), (0xb3,mode[1]), (0xf0,0x55), (0xf1,0xaa), (0xf2,0x66)]
    if len(packets) != 9*len(expected) or any(
        packets[9*i:9*i+9] != [0x39, int(i not in (4,5)), 0, 64 if i<8 else 0, 0,0,2, reg,val]
        for i,(reg,val) in enumerate(expected)):
        raise SystemExit(f"unexpected sequence {name}")
print('Tianma NT36532 dual DSI, DSC, 120/144 Hz command sequences and splash range verified')
