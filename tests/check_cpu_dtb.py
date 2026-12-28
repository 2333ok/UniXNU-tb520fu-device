"""Verify lapis EPSS and CPU TSENS mappings against a supplied live.dtb."""
import subprocess
import sys


def cells(node, key):
    raw = subprocess.check_output(['fdtget', '-t', 'x', sys.argv[1], node, key])
    return [int(x, 16) for x in raw.split()]


def check(node, key, expected):
    if cells(node, key) != expected:
        raise SystemExit(f"Unexpected {node} {key}")


epss = '/soc/qcom,cpufreq-hw'
check(epss, 'reg', [v for d in range(4) for v in (0x17d91000 + 4096*d, 4096)])
for cpu, domain in enumerate((0, 0, 3, 3, 3, 1, 1, 2)):
    path = f'/cpus/cpu@{cpu*256:x}'
    check(path, 'reg', [0, cpu*256])
    check(path, 'qcom,freq-domain', cells(epss, 'phandle') + [domain])
check('/soc/qcom,dcvs/l3', 'reg', [0x17d90000, 16384, 0x17d90100, 160])
check('/soc/qcom,dcvs/l3/sp', 'qcom,shared-offset', [0x90])
for bank, zones in enumerate((
        [f'cpuss-{i}' for i in range(4)] +
        [f'cpu-2-{c}-{n}' for c in range(3) for n in range(2)] +
        [f'cpu-1-{c}-{n}' for c in range(2) for n in range(2)],
        ['cpu-1-2-0', 'cpu-1-2-1', 'cpu-1-2-2', 'cpu-0-0-0', 'cpu-0-1-0'])):
    base = 0xc228000 + 4096*bank
    path = f'/soc/tsens{bank}@{base:x}'
    if cells(path, 'reg')[:2] != [base, 0x1ff]:
        raise SystemExit(path)
    for sensor, zone in enumerate(zones, 1):
        check('/soc/thermal-zones/' + zone, 'thermal-sensors', cells(path, 'phandle') + [sensor])
print('EPSS domains, MPIDRs, L3 vote and 19 CPU TSENS channels match')
