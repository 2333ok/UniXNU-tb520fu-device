"""Check lapis WCN7850 control and HSUART wiring against live.dtb."""
import subprocess
import sys


def read(path, name, fmt='x'):
    raw = subprocess.check_output(['fdtget', '-t', fmt, sys.argv[1], path, name], text=True)
    return raw.strip() if fmt == 's' else [int(cell, 16) for cell in raw.split()]


def check(path, name, expected):
    if read(path, name, 's' if isinstance(expected, str) else 'x') != expected:
        raise SystemExit(f"Unexpected {name} at {path}")


bt = '/soc/bt_kiwi'
uart = '/soc/qcom,qupv3_2_geni_se@8c0000/qcom,qup_uart@898000'
tlmm = '/soc/pinctrl@f000000'
check('/aliases', 'hsuart0', uart)
check(bt, 'compatible', 'qcom,kiwi')
check(uart, 'reg', [0x898000, 0x4000])
check(uart, 'status', 'ok')
check(uart, 'qcom,wakeup-byte', [0xfd])
gpio = read(tlmm, 'phandle')
check(uart, 'interrupts-extended', [1, 0, 461, 4] + gpio + [27, 4])
for name, pin in [('bt-reset', 17), ('bt-sw-ctrl', 18), ('wl-reset', 16)]:
    check(bt, 'qcom,' + name + '-gpio', gpio + [pin, 0])
handles = []
for lane, (signal, bias) in enumerate(zip(('cts', 'rts', 'tx', 'rx'),
                                         ('disable', 'pull-down', 'pull-up', 'disable'))):
    path = tlmm + '/qupv3_se14_4uart_pins/qupv3_se14_' + signal
    handles.extend(read(path, 'phandle'))
    check(path + '/mux', 'pins', f'gpio{24+lane}')
    check(path + '/mux', 'function', f'qup2_se6_l{lane}')
    check(path + '/config', 'drive-strength', [2])
    check(path + '/config', 'bias-' + bias, [])
check(uart, 'pinctrl-1', handles)
print('lapis WCN7850, hsuart0, GPIOs and bias verified')
