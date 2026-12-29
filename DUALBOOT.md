# TB520FU 全新安装双系统 · 主机模拟

适用范围为 lapis 256 GB、macOS 27.3 26C5035r、Linux / WSL2 和当前 dev 工作区。工具只生成主机普通文件，未集成 adb、fastboot、物理磁盘写入或真实 Android 安装。**禁止把 lun0.sim 写入设备。** 其 GPT 标识为模拟值，前 15 个分区只有布局，真实固件、校准数据、Android 系统和用户数据均不在其中。

## 布局

参考 [OnePlus 的分区模型](https://github.com/yzddmr6/onepluspad-2pro-macos/blob/c5dee36fa8637bc6b558168fc0609f5ae8750547/tools/installer/layout.py)，保留既有 userdata 起点，新分区按 8 MiB 对齐。采用本机 4 KiB LBA、16 个分区的历史探测记录和 TB520FU 的双分区 UFS 补丁。模拟假设 128 个 GPT 表项，末端 5 块用于备份表和表头。未核实真实磁盘 GUID、类型 GUID、属性、表项数和备份表位置，其他容量机型不可套用。

| 分区 | 默认规划 | 作用 |
| --- | ---: | --- |
| 1–15 | 原位置 | 比较名称、顺序和范围，模拟盘中没有原始内容 |
| 16 userdata | 96 GiB | 为 Android 留空间，未格式化或初始化加密 |
| 17 macos_esp | 1 GiB | 4 KiB 扇区 FAT32，放 UniXNU 菜单与载荷 |
| 18 macos | 24 GiB | 放原始 SHNGROOT v2，固定 26C5035r 的 6 项内容与整镜像 SHA-256 |
| 19 macos_data | 约 88.469 GiB | 接收全部剩余空间，默认逻辑 Data 为 80 GiB |

四个参数单位为整数 GiB。`--android-gib` 至少 16（规划器下限，尚未实测 Android 可用下限），`--root-gib` 至少 17，`--esp-gib` 至少 1。`--data-gib` 指种子逻辑容量。持久化窗口从分区末端扣除 1 GiB 日志预留、种子页数、每 32768 页一个位图块和一个头块，还必须留出 4 MiB 保护空间。保留 Data 分区剩余余量，不自动扩大 APFS。

## 用法

在现有工程根目录运行。依赖 Python 3.11+、mtools、同级 `work/dev` 框架及其 DarwinBoot 子模块。交叉检查还需要 C++17、OpenSSL 开发包、ASan/UBSan、patch 和已准备的 ShengUfs 源码。输出选 WSL ext4，支持稀疏文件和硬链接。每次指定尚不存在的目录。

```bash
D=work/tb520fu
P=$D/scripts/dualboot.py
mkdir -p build/dual-lab
python3 -B "$P" plan
python3 -B "$P" plan --android-gib 128 --root-gib 24 --data-gib 48 --esp-gib 2
python3 -B "$P" simulate --output build/dual-lab/default
python3 -B "$P" verify build/dual-lab/default
```

`simulate` 使用空白 DBR 测试头和标记文件，不能代替真实 APFS 种子。现有 B-109 main 载荷内的 Data 为 128 GiB。用下列组合测试真实输入，需要约 17 GiB 可用空间。保持原镜像不变，仅在模拟 ESP 副本里为 XNU 加入 `tb520fu-root-partition=macos tb520fu-data-partition=macos_data`。

```bash
W=tb520fu/macos-27.3-26C5035r/tb520fu_macos
python3 -B "$P" install-image --android-gib 48 --root-gib 24 --data-gib 128 --esp-gib 1 \
  --root "build/tb520fu-dev/$W/userdata/userdata-root.img" \
  --payload "build/tb520fu-main/$W/payload/payload.img" \
  --output build/dual-lab/main128
python3 -B "$P" verify build/dual-lab/main128
```

`install-image` 只接受匹配的 raw 根镜像和 208 MiB FAT 载荷。预检分区参数及种子，解出文件重建 FAT32，写入主备模拟 GPT、系统镜像和第一代空白 SHNGDATA 覆盖层，再读回校验。完成标志为 `verified.json`，包含布局与哈希。`verify` 可独立重算布局和复查内容。报告用于本地一致性检查，不鉴定来源可信性。不同 Data 容量需另行准备对应的 APFS 种子并重新打包载荷，不能修改尺寸字段凑数。不要发布含本地数据和固件的模拟盘。

## 回归测试

```bash
export TMPDIR="$PWD/build/dual-lab"
python3 -B "$D/tests/test_dualboot.py" -v
python3 -B "$D/tests/check_dualboot_probe.py" inputs/tb520fu/device-dump/probe.txt
bash "$D/tests/check_dualboot_layout.sh" build/tb520fu-main/feeds/ShengUfs-db0d9b56 \
  build/dual-lab/main128/lun0.sim inputs/tb520fu/data.dbr
```

最后一项在临时目录应用设备仓 UFS 0001 的 RootLayout.h 变更，使用生产解析器核对系统窗口、验证对象、Data 位置、种子身份与头部 CRC。它不执行 UFS 控制器代码。现阶段未包含 Stage 0、ESP 启动链、Android 切换、实际分区备份恢复或板端安装。开机双系统尚未验收。

## B-112 · 预启动选择逻辑与 ARM64 虚拟机菜单

本轮把两段分别测试，尚未用板级代码连接起来。

- `firmware/dualboot/selector.c` 是可独立编译的决策函数。复用 [OnePlus Stage 0 FDT 解析器](https://github.com/yzddmr6/onepluspad-2pro-macos/blob/c5dee36fa8637bc6b558168fc0609f5ae8750547/boot/stage0/stage0_fdt.h)，不导入其 PMIC 访问、地址和启动镜像挂钩。调用方必须提供经过确认的正常启动原因、可信的缓冲区长度、可用性和按键消抖结果。Android 路径缺失返回 STOP。仅普通启动且单独按住音量加、UEFI 可用、FDT 检查通过时返回 MENU。充电、恢复、异常模式及无按键默认回 Android。这里的键位是原型约定，尚未核对本机 ABL 是否截获。Android bootconfig 中的额外模式信息仍需由调用方识别。
- `scripts/stage-dualboot-menu.py` 从 B-111 的完整离线安装模拟重新校验并提取 ESP。独立创建只有模拟 GPT 和 ESP 内容的稀疏文件，加入 ARM64 UniXNU.efi 标准回退路径、图形菜单和可选的测试接收器。**不能在设备上使用 menu.sim 或 Receiver.efi。** 接收器只校验请求并故意返回 EFI_ABORTED，不启动系统。
- 菜单使用现有 oc-like 主题。上下键选择，回车确认，数字键直接选择。默认 10 秒执行 Android 项，即请求冷复位。只有未来设备端分流生效并释放按键后，复位才可能回到 Android。未实现触摸、开机键采样、Android 内核跳转或 ABL 封装。
- 真机平台 DSC 中 TB520FU_ENABLE_UFS=0。现有 XNU 内的 UFS 驱动不能代替启动前的 UEFI Block I/O。虚拟机用只读 virtio-blk、4 KiB 扇区与 AAVMF。真实 UFS 枚举、精确选择 macos_esp、板级 DarwinBoot 交接、失败回退仍待验证。

### 复现命令

从实际工作区根目录运行，准备 clang-18、lld-18、libfdt-dev、gcc、mtools、QEMU system arm 及 qemu-efi-aarch64。输入目录需为 B-111 的 install-image 输出。使用空的新输出路径，不会修改输入。

```bash
set -eu
D=work/tb520fu
O=build/menu-lab
SRC=build/dual-lab/main128
EFI=build/tb520fu-main/tb520fu/macos-27.3-26C5035r/tb520fu_macos/package/Build/Out/AARCH64-RELEASE/UniXNU.efi
bash "$D/tests/build_dualboot_checks.sh" build/tb520fu-main/feeds/mu_basecore-8f10084c/MdePkg/Include \
  "$O/bin" inputs/tb520fu/device-dump/live.dtb
python3 -B "$D/scripts/stage-dualboot-menu.py" "$SRC" "$EFI" "$O/plain"
python3 -B "$D/scripts/stage-dualboot-menu.py" "$SRC" "$EFI" "$O/probe" --receiver "$O/bin/Receiver.efi"
python3 -B "$D/tests/check_dualboot_qemu.py" "$O/plain/menu.sim" "$O/probe/menu.sim" "$O/results"
python3 -B -m unittest discover -s "$D/tests" -p 'test_dualboot*.py'
```

四项虚拟机测试覆盖默认倒计时复位、上下键选择后进入 XNU 请求接收器、无加载协议返回菜单和关机。结果目录含串口日志和 handoff.png。接收器检查 GPT 分区类型和名称、两个分区参数、持久化选项、DBRDISK1 魔数和打开内核后的 Mach-O 魔数，完整文件一致性由 B-111 校验。

## B-113　从 UEFI UFS LUN 0 识别独立 ESP

仅在主机和 AAVMF 验证。设备版 `LapisUfs.efi` 是独立 ARM64 Boot Service Driver，依赖前置 UFS 驱动发布整盘 Block I/O。没有改动板级 DSC、启动默认项、NVRAM 或 Android 分区。**未集成真机固件，不能把测试程序或模拟盘用于平板。**

- 参考 [OnePlus 的 UFS 加载器](https://github.com/yzddmr6/onepluspad-2pro-macos/tree/c5dee36fa8637bc6b558168fc0609f5ae8750547/firmware/ufs-loader) 的 GPT、ESP 切片及协议发布流程。SM8750 的时钟、SMMU 和 DMA 地址不能直接用于 SM8650。
- [TB520FU SteamOS](https://github.com/wnduddld0513/SteamOS-ARM-Port-TB520FU/tree/872db5c/external-and-mods/tb520fu/uefi/Platforms/Lenovo/tb520fuPkg/Include) 的 APRIORI 和 DXE 清单依赖联想 UFSDxe。这里沿用固件提供块设备的分层，不分发厂商二进制，不执行 WLUN START STOP UNIT。
- `firmware/dualboot/lapis_ufs.c` 只接受末端为 UFS LUN 0 的单实例设备路径，要求唯一匹配的固定整盘、4 KiB 块、60884992 块。缺失返回 EFI_NOT_FOUND，多个匹配返回 EFI_NO_MAPPING。通过对齐中转区按块读取，检查 MediaId。只对新发布的切片拒绝写入，不能限制其他驱动通过原始句柄访问。
- `lapis_esp.h` 验证保护 MBR、主备 GPT 的位置、CRC、磁盘 GUID 一致性、表项镜像、分区顺序、范围及唯一分区 GUID。仅接受规划器的 19 项布局，第 17 项是唯一 EFI 类型的 macos_esp，检查 FAT32 参数后发布只读 Block I/O、PartitionInfo 和独立设备路径。没有任意 FAT 卷回退。GPT 和 BPB 检查不能认证启动文件。
- 真机下一步需先核实平台是否暴露标准 UFS 路径和整盘、主备 GPT 几何及 FAT 驱动，确认现有分区枚举不会歧义。板上若缺少提供者，仍需适配 SM8650 传输层或兼容的固件驱动。板级选择器还需显式使用所发布的句柄加载菜单。保持 TB520FU_ENABLE_UFS=0。

沿用上一节生成的带接收器的模拟盘。需要 clang/lld 18、xxd、GCC、mtools、带 ufs 和 ufs-lu 的 QEMU 8.2 及 AAVMF。在工程根目录运行，输出使用专用目录。

```bash
D=work/tb520fu
T=build/ufs-lab
bash "$D/tests/build_ufs_checks.sh" build/tb520fu-main/feeds/mu_basecore-8f10084c/MdePkg/Include "$T"
python3 -B "$D/tests/check_ufs_qemu.py" "$T" build/menu-lab/probe/menu.sim
```

主机 ASan/UBSan 测试直接使用规划器输出，覆盖原始布局、两种容量、逐块读取失败、表损坏、CRC 正确但语义异常、路径及边界。虚拟机用只读 virtio 小盘启动 Probe.efi，独立的 QEMU PCI UFS 控制器承载只读 menu.sim。仅测试程序包含 PCI、控制器寄存器和 DMA 操作，按 AAVMF virt 的一致性及恒等映射假设运行。它将编译出的 LapisUfs.efi 原样交给 LoadImage 和 StartImage，并检查无提供者、多候选、介质变化、重复加载、越界和写保护。通过切片的设备路径加载 EFI/BOOT/BOOTAA64.EFI，再选择 macOS，由 B-112 接收器校验。检查 ufs.log 和 scsi.log，仅允许 LUN 0 的 READ CAPACITY(10) 和 READ(10)。测试不执行 XNU。
