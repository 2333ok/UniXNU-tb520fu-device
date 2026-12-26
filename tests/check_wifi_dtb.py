"""Compare lapis PCIe0 and WCN power data against a supplied Android live.dtb."""
from pathlib import Path
import re
import subprocess
import sys

source = Path(__file__).resolve().parents[1] / 'package/Tb520fuWifi'
pcie = '/soc/qcom,pcie@1c00000'
cnss = '/soc/qcom,cnss-kiwi@b0000000'


def cells(node, key):
    words = subprocess.check_output(['fdtget', '-t', 'x', sys.argv[1], node, key], text=True)
    return [int(word, 16) for word in words.split()]


def check(condition, label):
    if not condition:
        raise SystemExit(f'Wi-Fi DTB mismatch: {label}')


regs = cells(pcie, 'reg')
check(regs[:12:2] == [0x1c00000, 0x1c06000, 0x60000000, 0x60000f20, 0x60001000, 0x60100000], 'windows')
check(cells(pcie, 'ranges')[-3:] == [0x60300000, 0, 0x3d00000], 'MMIO')
for prop, phandle in (('iommu-map', 0x51), ('msi-map', 0x5a)):
    check(cells(pcie, prop) == [0, phandle, 0x1400, 1, 0x100, phandle, 0x1401, 1], prop)
check(cells(pcie, 'dma-coherent') == [], 'coherent')
group = pcie + '/pcie0_rp/cnss_pci0/cnss_pci_iommu_group0'
check(cells(group, 'qcom,iommu-dma-addr-pool') == [0x98000000, 0x18000000], 'DMA pool')
check(cells(group, 'qcom,iommu-geometry') == [0x98000000, 0x18010000], 'geometry')
check(cells(group, 'qcom,iommu-msi-size') == [4096], 'MSI page')
check(cells(pcie, 'perst-gpio')[1] == 94 and cells(pcie, 'wake-gpio')[1] == 96, 'PERST/WAKE')
check(cells(pcie, 'qcom,pcie-clkreq-gpio') == [95], 'CLKREQ')
check(cells(cnss, 'wlan-en-gpio')[1] == 16 and cells(cnss, 'qcom,wlan-rc-num') == [0], 'WLAN_EN/RC')
qrtr = '/soc/qcom,qrtr-mhi-cnss'
check(cells(qrtr, 'qcom,dev-id') == cells(cnss, 'supported-ids') == [0x1107], 'kiwi QRTR')
check(cells(qrtr, 'qcom,net-id') == [1] and cells(qrtr, 'qcom,low-latency') == [], 'QRTR link')
check(cells(cnss, 'reg') == [0xb0000000, 0x10000], 'IPA outside scan DMA window')
check(subprocess.check_output(['fdtget', sys.argv[1], group, 'qcom,iommu-pagetable'], text=True).strip() == 'coherent', 'CE ring coherence')
phy = (source / 'LapisPhy.h').read_text()
pairs = re.findall(r'\{(0x[0-9a-f]+), (0x[0-9a-f]+)\}', phy)
seq = [cell for a, b in pairs for cell in (int(a, 16), int(b, 16), 0)]
check(seq == cells(pcie, 'qcom,phy-sequence'), 'PHY sequence')
board = (source / 'WifiBoard.h').read_text()
rails = re.findall(r'\{"(\w+)", (\d+)\}', board)
check(len(rails) == 7, 'rail count')
tree = subprocess.check_output(['dtc', '-q', '-I', 'dtb', '-O', 'dts', sys.argv[1]], text=True)
for (name, mv), suffix in zip(rails, ('', '-io', '-io12', '-aon', '-dig', '-rfa2', '-rfa1')):
    key = 'vdd-wlan' + suffix
    handle, = cells(cnss, key + '-supply')
    pos = tree.index(f'phandle = <0x{handle:x}>;')
    resource = tree[tree.rindex('qcom,resource-name = ', 0, pos):pos].split('"')[1]
    low, high = cells(cnss, 'qcom,' + key + '-config')[:2]
    check(resource == name and low <= int(mv) * 1000 <= high, key)
print(f'PCIe0, {len(pairs)} PHY writes and {len(rails)} CNSS rails match the DTB')
