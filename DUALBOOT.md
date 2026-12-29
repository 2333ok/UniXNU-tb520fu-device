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

## B-114　SM8650 固件接口与独占热接管原型

本阶段只使用保存的 ELF、DTB 和模拟盘。两条路径分别编译，均未加入默认固件。B-113 的菜单和 GPT 条件不变。

### 优先使用已有的固件块设备

保存的 UFSDxe 原始 PE 哈希与 [SteamOS 的输入记录](https://github.com/wnduddld0513/SteamOS-ARM-Port-TB520FU/blob/872db5c/external-and-mods/tb520fu/uefi/patches/ufs-device-wakeup.json) 一致。PE 内有高通 LU0/LU1 GUID 表和硬件厂商节点模板。结合 uefi-sheng 的 QcomPkg.dec，LapisUfs.efi 新增精确匹配单个 gEfiUfsLU0Guid 硬件厂商节点和 End 节点，保留标准 UFS 路径。仍然拒绝分区句柄、多候选和不符的介质几何。静态证据无法证明真机安装的具体路径，必须另行枚举核对。没有执行、修改或打包原厂 PE。

### 可选的独占传输层

- LapisWarm.efi 供未来板级加载器显式调用。要求无任何 Block I/O 提供者、平台确保独占 HCI 和空闲上下文、恒等映射 RAM、设备属性 MMIO、持续供时钟，并传入含 NUL 的 ASCII LoadOptions `lapis-sm8650-exclusive-warm-v1`。该字符串仅声明交接条件，不能验证硬件所有权。当前加载器未接入，不能直接上板。
- `LAPIS_EXCLUSIVE_WARM` 仅在独立测试编译打开。MemoryMapLib 增加 GCC 的 0x177000 单页及 HCI 0x1d84000 长 0x3000，沿用 SMMU 0x15000000。对照 [Linux gcc-sm8650.c](https://github.com/torvalds/linux/blob/v6.15/drivers/clk/qcom/gcc-sm8650.c) 只读检查 GDSC 和三条时钟分支。需要链路已就绪、传统队列已停、无中断使能、无待处理请求或致命错误。拒绝活动 MCQ，不做 PHY、复位和冷启动。
- 参考 [OnePlus Transport.c 和 Stream.cpp](https://github.com/yzddmr6/onepluspad-2pro-macos/tree/c5dee36fa8637bc6b558168fc0609f5ae8750547/firmware/ufs-loader)，复用 ShengUfs d9cdb02 的 SmmuTakeover.h。只接受 36 位输入、未分配 SID 0x60 和空闲最高上下文。六页保留内存中三页建表，仅另外三页映射到 IOVA 0x40000000，分别供请求列表、命令及数据。拒绝占用中的映射。退出或失败时尝试停队列、恢复列表基址、撤销流和同步 TLB。无法确认停机时保留内存，不复用描述符。正常退出仍保留这六页，真实 XNU 交接有待验证。
- 只读指介质命令仅允许 READ CAPACITY(10) 与 READ(10)。独占路径会配置 HCI 队列和 SMMU 寄存器。Unit Attention 仅重试一次，超时后停止提交。SteamOS 曾在设备 WLUN 0xD0 的 02/04/02 处断言。此处不主动访问 WLUN，若 LUN 0 容量查询返回同样的 sense，则返回 EFI_NOT_READY，不发 START STOP UNIT。原厂驱动在发布协议前的断言不由此修复。

### 主机复现

使用已准备的工具链、SteamOS 872db5c、对应本地备份及 B-112 接收器模拟盘。下列路径相对工程根目录。

```bash
D=work/tb520fu
T=build/B114
F=build/tb520fu-main
python3 -B "$D/tests/check_lapis_stock_ufs.py" repos/SteamOS-ARM-Port-TB520FU \
  inputs/tb520fu/partitions/uefi_b.img inputs/tb520fu/device-dump/live.dtb
bash "$D/tests/build_sm8650_ufs.sh" "$F/feeds/mu_basecore-8f10084c/MdePkg/Include" "$T" \
  "$F/feeds/ShengUfs-db0d9b56" "$F/uefi-sheng/Silicon/Silicium/SiliciumPkg/Include"
python3 -B "$D/tests/check_ufs_qemu.py" "$T" build/B112/probe/menu.sim \
  --qemu build/B112/tools/usr/bin/qemu-system-aarch64 \
  --bios build/B112/tools/usr/share/AAVMF/AAVMF_CODE.fd
```

ASan/UBSan 主机测试模拟 SM8650 时钟、队列、SMMU 寄存器、响应异常和超时。虚拟机执行 LapisWarm 的拒绝接管检查，用 QEMU PCI UFS 和共用 ufs_io.h 发出读命令，通过模拟高通 LU0 路径运行 LapisUfs 并验证菜单交接。QEMU 8.2 返回的 sense 段长度字节序在 tests/qemu_ufs.c 单独适配。虚拟机未执行 SM8650 MMIO 或验证真实 DMA、功耗状态、Android 与 macOS 切换。

## B-115　板级只读诊断 LapisDiag.efi

独立 ARM64 UEFI 应用，结果输出到 ConOut。未接入默认 FV 或启动流程，不加载厂商驱动，不连接控制器，不建立 DMA 映射，不清状态位，不发写盘、复位或唤醒命令。仅在备份、主机和虚拟机条件下验证。固件自身执行 ReadBlocks 时可能操作队列或改变电源状态。

### 判读方法

数值均为十六进制。先看设备路径和回调来源，再看实际读结果。

- `BIO scan` 统计标准 UFS 或高通 LU0 的固定整盘路径。另有符合目标几何但路径不明的整盘、介质不匹配或多个候选时跳过读取。只接受 4 KiB × 60884992 块，IoAlign 不超过 4096 且为 0 或 2 的幂。
- `UFSDXE FV_CALLBACK_MATCH` 要求唯一 LoadedImage 的末端固件文件 GUID 是 0d35cd8e-97ea-4f9a-96af-0f0d89f76567，且 ReadBlocks 的入口地址位于该映像范围内。只说明运行时回调归属，不能核验二进制版本。转发桩或缺少 FilePath 都可能造成 UNCONFIRMED。高通 LU0 路径单独不足以确认原厂驱动。
- `READ OK LBA1` 表示唯一候选成功读取一次 4096 字节且 MediaId 未变。`GPT HEADER_OK` 仅检查主表头签名、版本、长度、位置与 CRC。允许原始 Android 布局，无需独立 ESP。未读分区数组和备份表，不输出盘内数据。失败无重试。返回 EFI_NOT_FOUND 表示没有已识别路径，EFI_NO_MAPPING 表示不可唯一安全读取，EFI_VOLUME_CORRUPTED 表示已读但头校验失败。
- `MMIO SKIP` 为默认行为。板级调用者必须先确认 MMIO 访问权限、供电和映射，再单独编译带 LAPIS_UFS_DIAGNOSTIC 的 MemoryMapLib，并在 LoadOptions 传入含 NUL 的 ASCII 字符串 `lapis-sm8650-diag-mmio-v1`。程序还检查 DXE GCD 描述符种类、读保护和窗口边界。不满足时显示 SKIP_MAP。该检查不能防止安全固件拒绝访问引起的同步异常。当前没有板级调用者，切勿据此推定寄存器可读。
- `before` 在枚举前，`after` 在唯一一次 ReadBlocks 返回后。GCC 检查 GDSC、AXI、AHB、聚合时钟，时钟不满足则不读 HCI。HCI、IRQ、QUEUE 记录 CAP、版本、启用状态、中断、门铃、运行和 MCQ 状态。STOPPED_READY 只描述采样瞬间，不能证明控制器无主。
- `SID60` 按有效 SMR 及掩码匹配 SID 0x60，记录命中数、首个槽位、SMR、S2CR、目标 CB 的 SCTLR、同 CB 的其他映射数和最高 CB 使用情况。SHARED 包括掩码覆盖和共用 CB。MULTIPLE、UNSTABLE、UNSUPPORTED、INVALID 均不能用于接管决策。未匹配时报告全局缺省策略。寄存器归属只能定位流和上下文，不能推断具体软件所有者。未采集字段以 ffffffff 标示，错误时忽略不完整统计。

### 主机复现

```bash
D=work/tb520fu
T=build/B115
F=build/tb520fu-main
bash "$D/tests/build_ufs_checks.sh" "$F/feeds/mu_basecore-8f10084c/MdePkg/Include" "$T" \
  --diag-test "$F/uefi-sheng/Silicon/Silicium/SiliciumPkg/Include"
python3 -B "$D/tests/check_ufs_qemu.py" "$T" build/B112/probe/menu.sim --diag-test \
  --qemu build/B112/tools/usr/bin/qemu-system-aarch64 \
  --bios build/B112/tools/usr/share/AAVMF/AAVMF_CODE.fd
```

ASan/UBSan 用模拟寄存器验证控制器与 SMMU。AAVMF 加载实际 LapisDiag.efi，覆盖无候选、对齐超限、重复候选、读取失败、介质变化、坏 GPT、成功读取七种情况。MOCK FV 范围内的 LoadedImage 是测试夹具，未执行联想 PE，读取失败、介质变化和坏 GPT 由测试回调注入。七轮均跳过物理 MMIO。唯一成功读来自 QEMU PCI UFS 的 LBA 1。后续菜单和接收器由 Probe.efi 启动，不能将整段 scsi.log 的读取次数计为诊断开销。

## B-116　板级启动诊断、屏显和留存

独立 DEBUG 固件使用 LAPIS_BOOT_REPORT 构建选项。默认 FDF 未定义该选项，不放入驱动。仅专用构建目录提供 LapisReport.efi 和 TRUE/END 依赖。DXE 注册首次 ReadyToBoot 回调，立即注销事件，调用 B-115 同源诊断，输出后停留约 8 秒，回到原 BDS 启动流程。结果异常或没有匹配整盘都不修改 BootOrder、不请求复位。无输出通道时跳过等待。该固件不包含 LapisWarm，不启用寄存器采样，不添加联想 UFSDxe。READ SKIP 仅表示本次未读取，不足以判断硬件故障。

- 输出走 ConOut 和 GOP Blt。参考 OnePlus UniXNULaunchDxe 复用 Mu GraphicsConsole 的 LaffStd 8×19 字形。无需调用 SetMode，按当前分辨率缩放。在 2944×1840 下使用三倍字形。屏幕放不下的部分以留存报告为准。
- 本次启动通过 EFI 配置表 f0676224-c451-4934-a8ba-339384c19750 发布驱动内的 DiagReport，供 ExitBootServices 前读取。检查 magic、used、truncated、status 以及 text 前 used 字节 CRC32，格式见 firmware/dualboot/diag_log.h。只在本次启动有效。
- 参考 SteamOS RamoopsLog.c 及保存的 live.dtb。板级版本向 0xa2000000 开始的 2 MiB ramoops 控制台追加结果，后半 2 MiB pmsg 不动。仅接受空头或签名正确、未环绕且剩余空间足够的线性记录。失败显示 Console record skipped。诊断不清空旧记录，不写 UFS、ESP 或 NVRAM。若 RAM 在重启中保留且后续 Linux 开启 pstore，可在 console-ramoops 日志中查找 TB520FU 和 LAPIS RESULT。掉电、重启清内存或后续系统覆盖均可能丢失记录。虚拟机使用独立模拟缓冲区。
- 模拟验证分两层。构建脚本解压实际板级 FD 并核对驱动 GUID、类型、依赖和 PE。AAVMF 用测试驱动触发两次 ReadyToBoot，检查只输出一次、CRC、显示停留、截图和菜单交接。无候选测试在模拟 UFS 注册前触发，之后提供模拟盘以验证后续菜单。未在 QEMU 启动高通 FD。

在工程根目录运行，指定全新输出目录，使用已经准备好的 dev 构建依赖。

```bash
D=work/tb520fu/tests
T=build/report-lab
bash "$D/build_diag_fd.sh" build/tb520fu-dev/dual "$T"
bash "$D/check_diag_boot.sh" build/tb520fu-dev/dual "$T" build/B112
```

FD 在 fv-work/Build/tb520fuPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd，两个场景各有 report.png、ufs.log 和 scsi.log。FD 不是可直接引导的 Android 镜像。B-117 已确认实机屏显及重启留存，但旧文本存在位差。精确 BDS 时序、看门狗余量及新版留存待验证。

### B-118 · 联想 UFSDxe 移植评估（仅主机）

B-117 实机见到诊断屏和重启菜单，未找到匹配 LU0。该 FD 没有联想驱动。对照 SteamOS-ARM-Port-TB520FU @872db5c 的 stock-inventory.json、APRIORI.inc、DXE.inc、docs/tb520fu-uefi-debug.md。用以下命令核对本地备份，仅在内存解析，不提取或执行厂商模块。

```bash
D=build/tb520fu-dev/dual
python3 -B work/tb520fu/tests/check_lapis_stock_ufs.py repos/SteamOS-ARM-Port-TB520FU inputs/tb520fu/{partitions/uefi_b.img,device-dump/live.dtb} --xbl inputs/tb520fu/partitions/xbl_config_b.img --dec $D/uefi-sheng/Silicon/Qualcomm/QcomPkg/QcomPkg.dec $D/feeds/mu*/MdePkg/MdePkg.dec
```

本机 uefi_b 和 xbl_config_b 按 ELF 最后一个文件段末尾取前 2905116 和 222756 字节，SHA-256 均匹配参考清单。分区尾部填充不参与此比较，未验证参考 boot.img。到 UFSDxe 为止 28 个厂商 PE 共 2400256 字节，原始 PE 和 DEPEX 均匹配。完整顺序由脚本锁定。下表按派发顺序列出核对重点，不能由此推出最小依赖集。

| 阶段 | 参考模块 | 移植前需验证 |
|---|---|---|
| 环境 | EnvDxeEnhanced 至 HALIOMMU | SEC 交接、HOB、SMEM、保留内存和 SID 0x60 归属 |
| 资源 | ULogDxe 至 ICBDxe | IPCC、CmdDb、RPMh、NPA、电压、时钟及互连可用性 |
| 平台 | ShmBridgeDxeLA 至 PmicDxe | SCM、TLMM、I2C、SPMI 权限及与现有按键驱动的访问冲突 |
| 块设备 | DiskIoDxe、PartitionDxe、SdccDxe、UFSDxe | 与源码版重复的驱动只能保留一套，逐个确认协议安装者及回调来源 |

UFSDxe 的 DEPEX 为 TRUE，不能保证入口运行成功。PE 含 Clock、PlatformInfo、SCM、Qseecom、BlockIo/2 等 GUID，静态常量不能区分发布和消费。参考 v8 在设备 WLUN 0xd0 的 ufs_open 返回空，sense 02/04/02，UFS.c:2168 断言。参考在 RVA 0xa468 用 START STOP UNIT 请求 active，改变设备状态。本次只校验原始 8 字节。v10 走到 UFS FAT 也不能证明本工程能复用。还需单独审核参考 ClockDxe 的 CESTA 重入、SPMI observer 和访问门控、PmicDxe 冷初始化延后及 GICv3 异常中断处理。

建议先做默认关闭的离线 FV 配置，核对完整派发表、内存图、重复 GUID、解压空间与回调，再按实证裁剪。现有 3 MiB 压缩 FD 余量 2467880 字节，不能直接用原始 PE 大小推断可装入。后续只在确认唯一 LU0、介质和协议来源后复用单块读取。厂商初始化可能主动操作硬件，即使上层只读也须单独评审。本轮未注入厂商模块、应用补丁或开启独占模式。

### B-118 · ramoops 冗余记录

每次追加一组 LPR2，三份各 4160 字节，共 12480 字节。仅向空白或合法线性 console 追加，空间不足时整组跳过。每份含 LPR2A/B/C、截断标志、8 位十六进制长度、16 位十六进制 EFI 状态、换行、正文、8 位十六进制 CRC32 和换行。校验覆盖至正文末尾，副本编号按空格处理，尾部填充不参与。独立于 EFI 配置表的正文 CRC。

保留二进制原件，不能经文本转换。以下命令从工程根目录运行，第二条需要本地 B-116 和 B-117 对照样本，第一条的输入为后续导出的 console 文件。

```bash
python3 -B work/tb520fu/scripts/read-lapis-log.py console-ramoops-0
python3 -B work/tb520fu/tests/check_diag_recovery.py build/B118/check-log build/B116/final/missing/ufs.log build/B117/report.bin
```

至少需要一个可定位的副本标记和完整组空间。优先使用校验一致的有效副本。三份校验均失败时逐位多数表决并重新验 CRC，成功显示 crc_ok=0/3。拒绝冲突、重叠歧义或无法校验的结果。CRC 不提供真实性保证，不能修复旧版无校验文本、整组丢失或相同位置的共同损坏。B-117 六处位差仅用于回放，不能据此还原当时的真实状态。

### B-119 · 独立原厂 UFS 离线配置

仅供主机核对。**不要引导、分发或刷写此 FD。** 它不含 BDS，无法触发正常的 ReadyToBoot 路径。原厂驱动可能改变时钟、电源和存储状态。未复制 SteamOS 的四项厂商 PE 补丁，没有引入独占驱动。

在 WSL 工程根目录运行。要求 B-118 的本地备份、SteamOS 872db5c 和准备好的 dev 依赖。选用尚不存在的输出目录，内部包含私有二进制文件。省略最后两个参数即沿用源码诊断配置，默认构建不需要原厂输入。

```bash
set -e
D=work/tb520fu/tests
B=build/tb520fu-dev
T="$B/stock-ufs-lab"
python3 -B -m unittest discover -s "$D" -p 'test_dualboot*.py'
bash "$D/build_diag_fd.sh" "$B/dual" "$T" --stock-ufs-offline .
bash "$D/check_diag_boot.sh" "$B/dual" "$T" build/B112
```

- tests/stock_fv.py 在新建的 fv-work 中生成二进制 INF、DSC 和 FDF。按参考 APRIORI 截取至 UFSDxe 的 40 项，含 12 项源码和 28 项原厂模块。追加 LapisReport 供打包校验。仅保留原厂 DiskIoDxe、PartitionDxe，排除源码按键 SPMI 访问者、IortDtDxe、独占路径和菜单。不改变源树 overlay。
- 从压缩 FD 解出实际 FV，核对 FFS 文件表、APRIORI GUID 序列、PE 字节和 DEPEX。用 DEC 检查 Clock、SCM、PlatformInfo、DiskIo、BlockIo、BlockIo2 的 GUID 分布。53 次 PUSH 有 52 次在更早的 PE 找到对应常量。PcdDxe 对 gEfiPcdProtocolGuid 的引用在自身，源码 Pcd.c 发布它，APRIORI 允许优先调度。静态检查无法确定运行时协议生产者、句柄数量或控制器所有权。
- 本轮压缩 FD 使用 553584 / 3145728 字节，解压 FV 占 2859008 / 4194304 字节。FVMAIN 的 99% 是自动取整后的卷内占用。保持原 FD、栈、SEC/Sched 堆、SMEM 和 FV 预留位置。保留 console+pmsg 共 4 MiB，DXE 堆在 0xd3000000 截止，不照搬参考的 0xd3a00000 末端。静态区间通过不代表实际解压临时空间和运行时分配已验证。
- AAVMF 仅运行测试版诊断驱动和模拟 UFS，分别验证可读 LU0 和缺失候选路径。主机另行解析离线固件并按派发表回放。下阶段先检查 PcdBuildXblHobs=FALSE 与 EnvDxeEnhanced 对交接数据的要求、SID 0x60 归属和原厂初始化副作用。禁止把该离线配置作为可启动版本。
- 对照默认 DEBUG FD，发现两个实质文件 GUID 冲突。DiskIoDxe（6b38f7b4-ad98-40e9-9093-aca2b5a253c4）和 PartitionDxe（1fa1f39e-feff-4aae-bd7b-38a070a3b609）与原厂同 GUID、不同 PE。两配置各自只保留一份，并按字节校验离线版使用的原厂 PE。默认配置的 52 个 FFS GUID 与 B-118 一致，28 个原厂 PE 无一出现在默认卷。不同输出目录的 DEBUG 二进制不保证逐字节复现。

### B-120 · 原厂链执行前的兼容性审计（2026-12-29）

本次只检查 B-119 产物、原厂备份和参考源码，未运行厂商代码。下列地址只适用于 B-118 校验过的版本。B-119 仍限离线，不能直接引导。

#### 启动交接

- [SteamOS 固定的 PlatformPei.c](https://github.com/Project-Silicium/Mu-Silicium/blob/8d73b66ab554f9ab6134b58839bb1e46ebd47688/Silicon/Qualcomm/QcomPkg/Library/PlatformPeiLib/PlatformPei.c) 在 PlatformPeim 中无条件调用 GetXblHobAddresses 和 BuildXblHobs。现有 dev 依赖 66421cb 的 XblProtocols.c 和 EFIKernelInterface.h 与该版本 Git blob 相同，但 PlatformPei.c 增加开关。B-119 的 PlatformPeiLib/DEBUG/AutoGen.h 确认 PcdBuildXblHobs=0，只构造常规 FV HOB，跳过此处六类 XBL 交接。
- EnvDxeEnhanced 的 0x1204 → 0x15d4 → 0x2810 调用 0x622c。它以 0xf118 的 InfoBlk GUID 查找 HOB，读取 +0x18 的 64 位指针，空值在 0x2828 跳至 0x28ac，断言后停在 0x28c4。0x6d78、0x2c18、0xa354 另查 Scheduler、DTB Extension 和 Shim。存在空值分支，不能把每个 GUID 都定为硬依赖。Prodmode、FvList 未见直接 GUID 常量。Info_Blk 0xa7601000 预留页本身不能替代有效的 HOB 和内容。
- 用 uefi_b.img 的 PT_LOAD（文件偏移 0x1000，基址 0xa7000000）在首个 1 MiB 按 XblProtocols.c 的指令特征和 GUID 核对。相对偏移 0x15420 对应 DTB Extension 0xa703f0e8，0x2ba24 对应 Scheduler 0xa703fd38。调度表版本 0x1000b，当前头文件定义至 0x10006，Lock 字段 +0x58 指向 0xa703fd10，InitLock 指向 0xa702baac。静态地址和字段相符，不能证明热启动时表、堆和函数仍有效。BootShim 附带嵌入盘时还会在 0xa70ff000 写 24 字节邮箱。
- 不盲开 PCD。启用后 CreateFvList 会调用遗留调度器的 InitLock。下一步应先在主机验证有界解析、缺失或重复候选、错误版本及越界指针，避免直接调用遗留函数。默认源码版保持关闭。

#### SID 和 DMA

- 按 live.dtb 各控制器的 #iommu-cells 解析 iommus。apps-smmu@15000000 的 phandle 为 0x51，89 个引用按掩码匹配 0x60，仅 ufshc@1d84000 的 (0x60,0) 命中，4 个 iommu-map 区间均不覆盖。入口落在 anoc_1_qtb@16f1000 的 [0,0x400)，qcom,handoff-smrs 的 (0x1c00,2) 不覆盖。Android fastmap 配置与 UEFI 当时的路由是两项不同证据。还没有当前启动的 SMR、S2CR、CB 及共享者快照，不能认定空闲、旁路或已归某固件独占。
- HALIOMMU 在 0x151c 安装协议 54b6d3b4-5d33-4f91-8600-6c41d5deb19a，UFSDxe 在 0x19198 查找该 GUID。0x3e04/0x3e14 经 0xae1c 调用 0x190f0，包含域创建、配置及 0x19230 绑定 UFS_MEM 的路径，早于 0x3e38 的 WLUN 打开。两份 ConfigurationMapLib 都列出 EnableUfsIOC 和 UfsSmmuConfigForOtherBootDev 为 1，运行时取值和实际分支未知。仅限制上层 ReadBlocks 无法保证初始化不改变 DMA 路由。
- **更正 B-119 的覆盖范围**。stock_fv.py 的 regions() 直接解析 C 文本，会计入条件编译块。用 llvm-dis-18 检查 B-119 MemoryMapLib.obj 并交叉检查 Sec.efi，SMMU 存在，UFS_HCI 和 UFS_GCC 均未编入。静态区间与容量结果仍成立。需另核对 DAL/HWIO 动态映射，不能由此推断实际访问权限或直接打开接管宏。

#### 四项补丁的取舍

按 [SteamOS 调试记录](https://github.com/wnduddld0513/SteamOS-ARM-Port-TB520FU/blob/872db5c/docs/tb520fu-uefi-debug.md) 与[当前适配说明](https://github.com/wnduddld0513/SteamOS-ARM-Port-TB520FU/blob/872db5c/external-and-mods/tb520fu/uefi/README.md)，逐项将 stock-inventory.json 的 RVA 按 PE 节表转换，四个文件共五处原始字节全匹配，未应用任何补丁。

| 模块与 RVA | 证据与建议 |
|---|---|
| PmicDxe 0x11d14 | v2 异常栈指向冷初始化访问。运行原厂链前优先隔离冷初始化并保留协议，另查其他入口。避免把返回成功当作硬件初始化完成。 |
| SPMI 0x3668、0x6f00 | v17 整体停用破坏 PmicDxe 注册依赖，v21 写通道仍外部中止。需保留协议并限制访问。v22 含驱动保护和配套异常处理，参考仅主机验证。不能单搬两个 PE 位置，亦不能断定缩减链必经同一写路径。 |
| ClockDxe 0x7d3c | v6 显示丢失，v8 跳过重复 CESTA 后达到 UFS。保留时钟服务，列为显示交接候选，尚无单变量证据证明是 UFS 必需条件。 |
| UFSDxe 0xa468 | v8 设备 WLUN 0xd0 返回 02/04/02，v10 已越过此处并到达 FAT。若遇同一状态，优先评估条件式 START STOP UNIT active。参考替换会主动改变电源状态，当前只读阶段不采用。 |

### B-121 · 离线 XBL 交接与已编译内存表验证

B-119 的独立构建命令现自动运行 tests/lapis_hob.py 中的检查。也可从工程根目录复核已有的本地构建，不需要设置 PACKAGES_PATH。

```bash
root=$PWD
T=build/tb520fu-dev/B121-stock
(cd "$T/fv-work" && python3 -B "$root/work/tb520fu/tests/stock_fv.py" handoff "$root")
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

- 仅支持已锁定的 lapis 原厂 ELF 和当前 ARM64 DEBUG 布局。原厂 SEC 首 MiB 排除末页邮箱，按有限的 15 条指令窗口解析两个直接注册模式，核对 GUID、版本、对齐、表边界及入口是否落在代码段。不调用原厂函数。EnvDxeEnhanced 的四个 HOB GUID 和实际 PlatformPeiLib AutoGen.h 另行校验。
- 命令成功表示符合已知的**离线配置**。预期同时出现 XBL static inputs PASS 和 EnvDxe handoff BLOCKED。当前 PCD 为 0，PlatformPei 不提供 InfoBlk HOB，不能引导。check_hobs 只模拟指针型 GUID HOB 的结构与值，不读取真实运行时列表。没有验证 InfoBlk 内容、调度器存活、DMA 路由或硬件访问权限。
- 从 Sec.efi 的 PE 和最终 FD 的 SEC TE 数据段分别提取 72 字节一项的描述表。两表逐字节核对，源文件只用于对照期望集合与范围。48 项包含 SMMU，静态映射不覆盖 UFS_HCI 或 UFS_GCC。映射数量、属性或范围异常需先检查编译开关与 ABI。不能据此推断动态映射。
- 主机测试覆盖候选缺失与重复、版本及地址异常、HOB 长度与终止、空指针、重复 GUID 和意外 MMIO 覆盖。AAVMF 仍按 B-119 步骤使用模拟诊断驱动，未运行原厂 FD。未开启原厂补丁、独占接管或 XBL HOB。

### B-122 · 不调用遗留调度器的交接边界（离线研究）

**结论**　可以单独构造 InfoBlk 指针 HOB 并用自有消费者验证。不能因此放行未修改的 EnvDxeEnhanced。B-121 的交接受阻结论保留，还存在一个发生在 InfoBlk 判空之前的构造函数依赖。

#### InfoBlk 的两层结构

依据已锁定的 uefi_b.img（SHA-256 6c373fca1377fc4230a87a93da97c9dc0fbba7353d22b23f645cd3ea12ae0cad）。以下 SEC 地址为整个文件的偏移，减去 0x1000 再加 0xa7000000 才是该 PT_LOAD 的地址。EnvDxeEnhanced 位置均为 PE RVA。

| 证据 | 可复用的约束 |
|---|---|
| SEC 0x10118–0x10134、0x14de0–0x14e94 | 初始化函数拒绝空地址及重复初始化，将清零长度下限设为 0x5d8，然后写入小端 0x6b6c4249（IBlk）与 0x00010010。0x5d8 是这个版本的结构边界，不代表整页都可以重新初始化。 |
| SEC 0x10174–0x101a0、0x114ac–0x114e4 | 另有 +0x20、+0x28、+0x144 写入。字符串路径将内容复制到页内 +0x5d8，并将其指针写入 +8。不能将尾部视作空闲缓冲，不能只伪造头部。 |
| SEC 0x14eb0–0x14edc、Env 0x622c–0x624c | GUID 90a49afd-422f-08ae-9611-e788d3804845，GUID HOB 总长 32，+0x18 为 8 字节物理地址。仅在校验后才可发布地址，不能内联 4 KiB 页面或再增加一级指针。 |
| Env 0x281c–0x2844、0x1e10、0x8f78 起 | 会回写 +0x70、+0x98 及其他位置，消费者要求可写并且生命周期足够长。不能把原厂保留页当只读占位符传入。 |

联想和 SteamOS 均预留 Info_Blk 0xa7601000+0x1000。参考 [PlatformPei.c](https://github.com/Project-Silicium/Mu-Silicium/blob/8d73b66ab554f9ab6134b58839bb1e46ebd47688/Silicon/Qualcomm/QcomPkg/Library/PlatformPeiLib/PlatformPei.c) 只转交地址，没有重建上述内容。UEFI 分区文件包含初始化代码，不包含当前开机的 RAM 页。没有证据表明它在二次引导时一定有效。

#### 调度器调用链

对照 SteamOS 872db5c 的 APRIORI 和 B-121 原始 EnvDxeEnhanced（SHA-256 584d41eba0f751eb205ceb216bed2c66b5b751bb6bf679cf5cab62a3ac41da91）。

1. PlatformPei 的 BuildXblHobs 在 Scheduler 非空时通过 CreateFvList 调用旧 Lock.InitLock。按当前实现传入两个零地址可以跳过此段，但仍同时发布 InfoBlk、Shim、Prodmode，且没有校验 InfoBlk 内容。单独开启 PCD 会先扫描旧 SEC，不满足本方案。
2. Env 0x118c 先运行构造函数列表。0x1368 → 0x6c94 查询 Kernel 协议，失败或空值时经 0x6d58 查 Scheduler HOB。0x14b8 → 0x7c4c 查缓存，未命中且没有接口时返回 EFI_NOT_FOUND，0x14cc–0x14fc 转到 ASSERT。其后才是 0x1204 → 0x15d4 → 0x2810 读取 InfoBlk。B-121 中排在 Env 前面的 DxeCore、PcdDxe 未检出这两个 GUID 的字面值，不能假定已有提供者。
3. 0x7c74 取接口 +0x48（WDog），0x7c34 在非空时经 +0x20 间接调用，见 0x9020 异常路径。0x2884 → 0x2728 另有 UefiCfg 锁路径，0x27a0 → 0x6ab4 对版本足够且 Lock 有效的接口在 0x6b04 调 InitLock。即使本地 SEC 跳过 FV 锁，直接发布旧表仍可让 DXE 使用旧函数。不能用空函数表、总返回成功的桩或关闭断言替代服务。
4. Env 0x2c18 还有 DTB Extension 路径，非空时复制 0x138 字节并尝试发布协议。旧表的浅拷贝不消除函数指针。ShimLoader.c 提供本地 UEFI Config 和 SerialPort 查询，但 ShimInstallLib 目前不保存注册。尚未证明足以覆盖所有原厂调用。

#### 建议的离线验证顺序

- 首先保留 PCD=0。在独立主机模型中分开校验保留地址、可写属性、头部、长度及已知内嵌指针。只在合成私有页模拟初始化，未知字段和回调默认拒绝。拒绝直接清空原厂页、重复 HOB、跨页或未终止字符串。用自有测试消费者模拟写入并比较邻接哨兵。当前实际只验证了合成头部编码和指针 HOB，没有完整页样本。
- 对不含原厂驱动的模拟环境单独构造 InfoBlk HOB。禁止 GetXblHobAddresses、CreateFvList、旧 Scheduler/DTB Extension 以及旧 Kernel 协议回退。真实固件若检测到既有同名接口需先确认来源，无法证明则停止派发。不要让测试消费者的成功自动放行原厂驱动。
- 若必须执行原厂 Env，先审核本地实现的 Kernel 协议可行性，逐项覆盖 WDog、Mutex、Lock 与异常路径，包括失败语义和退出生命周期。更小的备选方案是只实现下游所需的源码协议并保留静态内存图，分别核实 RAM Partition、配置和 SMEM 的使用者，未确认前不派发 RamManagerDxe 或 UFS。两种方案均未实现。维持 B-119/B-121 仅供离线和 DMA 归属未定的限制。

### B-123 · 私有 InfoBlk 页与独立模拟消费者

tests/infoblk/ 只编译主机测试与 AAVMF 应用。无需任何联想二进制。下列命令从工程根目录运行，最后一级输出目录必须尚不存在，依赖已准备好的 dev Mu 头文件与 B-112 QEMU/AAVMF。

```bash
bash work/tb520fu/tests/infoblk/check.sh build/tb520fu-dev/infoblk-lab
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

- init.c 只接受新分配并清零的私有区。页中写 IBlk、0x10010 和 +8 的页内指针，字符串位于 +0x5d8，最大长度 2599 字节，另留一个 NUL。独立流为 32 字节 InfoBlk GUID HOB 加 8 字节结束标记。测试不读取原厂保留地址、不发布 HOB、不链接原厂模块。
- consumer.c 单独接收持有者提供的页地址和容量。验证精确长度、地址对齐、互不重叠、头部、GUID、地址值、字符串长度与终止、未定义区域为零。只比较编码指针，不解引用输入指针。完成全部校验后仅在 +0x70 与 +0x98 写两个 64 位测试标记。标记不代表真实系统表或分配地址，未知字段不作推断。该严格格式仅适用于私有样本。
- exercise.c 在主机和 ARM64 AAVMF 运行同组测试。检查 1、37、2599 字节输入，拒绝超长、内嵌零、重复初始化、截断、错误指针、未终止和重复回写。逐字节扰动全部 40 字节 HOB，失败前后比较完整缓冲区。前后各一页使用哨兵字节，属于软件检查。simulate.py 另用 B-121 解析器读回主机 C 输出，独立比较两个 4096 字节快照。QEMU 仅挂载只读临时 FAT，串口应出现 LAPIS PRIVATE INFOBLK PASS。
- 这一步验证数据格式与受限回写。未接入真实 HOB 链，未解决 B-122 的 Kernel、WDog 和锁构造依赖。InfoBlk.efi 仅用于模拟器。原厂离线 FD 仍不可引导。

### B-124 · 原厂 Kernel 服务的最低依赖与源码替代（2026-12-29，离线研究）

**决策**　先用自有消费者验证服务语义，保持 B-123 私有页隔离、交接 PCD 为 0。只替换 EnvDxeEnhanced 无法消除其他原厂模块的 Kernel 依赖。以下是主机模型的下限，尚不足以在 DXE 发布协议或启动原厂固件。

#### 启动顺序与证据

- TB520FU SteamOS 872db5c 的 tb520fuPkg/Include/APRIORI.inc 将 EnvDxeEnhanced 放在 DxeCore、Pcd 之后，早于 CPU、GIC 和 Timer。后续还有 SmemDxe、RamManagerDxe、DALSys 和 UFSDxe。DXE.inc 中有 QcomWDogDxe，不能据此认定早期已有 Kernel.WDog。其 Mu 8d73b66 的 PlatformPei.c 在 CreateFvList 中调用 Scheduler 的锁，不能照搬。
- 参照 Mu-Silicium 66421cb 的 EFIKernelInterface.h 和 B-121 的 EnvDxeEnhanced.efi（SHA-256 584d41eba0f751eb205ceb216bed2c66b5b751bb6bf679cf5cab62a3ac41da91）。下表为 llvm-objdump-18 -d 的本版 RVA，表偏移均为 AArch64 十六进制。

| 服务 | 已见路径 | 最小建模范围 |
| --- | --- | --- |
| Kernel | 118c → 1368 → 6c94，6cd0 查 b5062be7-170b-4a32-be21-689262ff4399，失败可走 6d58 旧 HOB。6cec–6d44 在成功路径复制 +08 至 +40 及 +58 | 首字段 UINT64 Version，表至少 0x60 字节。+28 Mutex、+48 WDog、+50 GetLibVersion、+58 Lock。即使低版本也会读取 +58。以 0x10005 为锁分支测试值，不冒充原厂 1.11。模型缺服务立即失败，不回落旧 HOB |
| WDog | 14b8 → 7c4c，Kernel 缺失返回 EFI_NOT_FOUND。7c70 附近缓存 +48，不验证子表。9020 异常路径经 7c34 访问子表 +20 ForceBite | 保持 Enable、Disable、SetBiteTimeout、ForcePet、ForceBite、SetPetTimerPeriod 六槽签名。模拟 ForceBite 记为致命失败并停止该用例，其他未建模调用也报告失败。禁止触发硬件或拿 SetWatchdogTimer 顶替 |
| Lock | 本地 DDRInfoNotifyFlag 为 0 的配置路径 2884 → 2728，27a0 → 6ab4 调匿名 InitLock，27e0 安装配置协议。2a94、2ab0 经 6c2c、6c60 取放锁。另有 89a4 → a7dc，状态不等于 3 时 a804 → bc00 → 6b70 请求 SMEMLOCK，bc34、bc84 转取放锁 | +00 普通、+08 递归初始化返回 EFI_STATUS 和有效句柄，+10 销毁、+18 获取、+20 释放均为 VOID。名字最多 8 字节，同名共享底层对象，匿名隔离。验证所有者、递归层数、引用寿命。1.5 及以上取放路径不能容忍空 Lock |
| Mutex | 旧版锁分支 6b34 → a530 将名字打包，6a20 等包装器使用 Kernel+28。不能由此推断每次走新版 Lock 都要调用 Mutex | 独立建模线程级非递归互斥。+00 可选 UINT64 ID 返回指针，+08 销毁，+10 获取、+18 限时获取、+20 释放返回有符号 KStatus，+28 查询当前所有者。区分成功、未就绪、参数错误和超时，不能混用 EFI_STATUS |

**离线复核**　在 B121-stock/fv-work/Binaries/tb520fu 下逐个扫描 28 个子目录的 EFI。取 Env 文件偏移 0x7c70 的 12 字节 a00000b4082440f9e0031faa，各文件唯一命中。命中点减 0x24 后，逐个四字节对齐检查 BL 的 PC 相对目标，各有一处直调。抽查 Env 14b8 → 7c4c、SmemDxe 1394 → 1d68、UFSDxe 12ac → 87a8。另以 Env 文件偏移 6cd8、6c44、6a48、6b94 起各 12 字节比对，Kernel 结果检查、Lock 版本检查、Mutex 包装、递归初始化片段分别命中 28、15、15、11 个文件。这只证明存在相同指令片段，不能确定每次启动的执行路径，也不能排除不同编译形式。

#### 用源码替代 Env 的边界

1. 可先保留固定内存图与 432 MiB DXE 堆，独立实验排除 RamManagerDxe。B-121 的 RamManagerDxe/DEBUG/AutoGen.c 有 GetRamPartitions 构造依赖。若保留此驱动，需按 RamManagerLib/RamManager.c 提供 5172ffb5-4253-7d51-c641-a701f973103c，先空缓冲查询返回 EFI_BUFFER_TOO_SMALL，再返回 Base、AvailableLength 等真实分区数据。Env 在 24d4–2520 条件发布。不能虚构可用内存或覆盖保留区。
2. 可用源码做只读配置样本。ShimLoader.c 的 0x10002 配置接口不能直接替代 Env 的 f318 表 0x10004。其余 27 个文件未发现配置 GUID dc241e53-498b-3b59-ad17-c8b29e6b36a8 字面量，仍需检查间接调用。Env 在 2bf8–2c60 从 DTB Extension HOB 浅拷贝 0x138 字节并发布 0389b776-625f-11eb-83be-c741a913de34。UFSDxe、PmicDxe、Smp2pDxe、I2C、HALIOMMU、SSRDxe、DALTLMM、SdccDxe 都含此 GUID。先核实方法、指针归属与生命周期，不能照抄旧地址。DALSys 的 SMEM 依赖另由 SmemDxe 提供。
3. 下一步只做主机 ABI 与行为测试。用虚拟所有者和单调时钟覆盖截表、缺槽、同名冲突、普通锁重入、递归平衡、越权释放、超时、销毁后访问及异常停止。禁止在高 TPL 或中断中等待。若将来考虑真实协议，必须先审完其余中断、定时、线程、事件、信号量、自旋锁和多核调用，确保 Env 前唯一注册、回调退出后再释放、ExitBootServices 后无引用。当前不发布协议、不加载原厂 PE。

### B-125 · Kernel 兼容服务主机模拟器（2026-12-29）

仅运行 Linux 用户态 ELF。tests/kernel_sim 直接引用 B-124 的 Mu EFIKernelInterface.h 和 MdePkg 类型头，不链接 UEFI 库、板级启动代码或原厂模块。无 HOB、协议发布、物理地址访问或真实看门狗操作。

从工作区根目录运行，传入未使用的输出目录。默认使用 PATH 内的 qemu-aarch64。当前工作区单独解包了 Ubuntu qemu-user 和 libcapstone4，可使用下面的环境变量。

```bash
T=$PWD/build/tb520fu-dev/B125/tools/usr
LD_LIBRARY_PATH=$T/lib/x86_64-linux-gnu QEMU_AARCH64=$T/bin/qemu-aarch64 \
  bash work/tb520fu/tests/kernel_sim/check.sh build/tb520fu-dev/B125/recheck
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

- sim.c 编译期核对四张表的大小、关键槽偏移和状态宽度，赋值由编译器检查签名。仅接受本例的 0x10005、已知子表地址和回调。其他 Kernel 服务必须为空。valid_model 是本地对象检查，不解析外部内存。
- 每例重置，最多各 32 个 Mutex 和 Lock 句柄，例内不复用。非零 Mutex ID 重复申请被拒。匿名锁独立，1 至 8 字节同名锁共享对象，不混用递归与普通类型。持有时不允许销毁。actor(0) 模拟非线程上下文。
- 无真实并发。虚拟时钟采用 64 位 tick，限时参数为 32 位。预设释放恰在截止点时成功，零延迟立即释放，提前释放取消旧事件。无释放计划的无限等待返回 ERR_NOT_READY。以上是模拟策略，不推断原厂时间单位或阻塞语义。
- exercise.c 用独立异常边界捕获 VOID 操作错误。ForceBite 终止本例，其余五个看门狗调用均报告未建模，不模拟真实复位或喂狗。日志 result 非零表示捕获到预期异常，未捕获或异常类别错误均使测试失败。
- GCC ASan/UBSan 和静态 ARM64 Linux ELF 在 QEMU user 8.2.2 下各通过 21 次用例执行（含一次异常后重复测试），输出逐行相同。既有 32 项回归通过。未验证真实调度、TPL、硬件或原厂消费者，B-124 的固件限制不变。

### B-126 · DTB Extension、Kernel 调用与 UFS 兼容边界（2026-12-29，静态审计）

```mermaid
flowchart TD
    A[分区与安装模拟 B-111] --> B[菜单及虚拟 UFS 只读 ESP B-112/113]
    B --> C[板级诊断 B-117 未找到匹配 LU0]
    C --> D[原厂模块离线组装与交接检查 B-118 至 B-122]
    D --> E[私有 InfoBlk 与服务模拟 B-123 至 B-125]
    E --> F[B-126 审计真实调用点]
    F --> G[B-127 主机模拟配置读取和电源通知通过]
    G --> H[B-128 至 B-129 离线选树、映射与裁剪回放通过]
    H --> R[B-130 SEC 清理路径与诊断记录离线回放]
    R --> S[B-131 清理前采样与共享 CB 模拟通过]
    S --> T[B-132 EL1 和 EL2 独立诊断导出验证]
    T --> U[B-134 已实测 SID 0x60 路由到 CB0]
    U --> V[B-136 CB0 翻译关闭 六槽已核对]
    V --> K[尚缺二次引导时的 CPU 页表与 DMA 归属证据]
    K --> I[获准后 验证板级只读 LU0 与独立 ESP]
    I --> J[另行授权后 验证安装和双系统启动]
```

**结论**　单独模拟 UFSDxe 可以先限定四个 DTB 方法和 MpCpu 电源通知，加上 B-125 中的构造与锁语义。不能用这套裁剪表启动整条原厂链。B-125 要求 MpCpu 为空的检查仅适合原测试样本，不能原样用于新的消费者。

#### 审计范围与复核方式

- SteamOS-ARM-Port-TB520FU 872db5c 的 tb520fuPkg/Include/APRIORI.inc 第 18–41 行先后列出 HALIOMMU、IPCC/Smp2p/SSR、RPMh、Clock、TLMM/I2C、PMIC、SDCC 和 UFS。这是调度顺序，不能据此把每个模块都认作 UFS 的直接依赖。docs/tb520fu-uefi-debug.md 的 v8 在 0x3e38 打开设备 WLUN 遇到 NOT READY，不能证明本工程已到此处。该仓的就绪处理改动不解决协议兼容问题。
- 本地 B121-stock/fv-work/Binaries/tb520fu 下 28 个 EFI，UFSDxe.efi SHA-256 为 6a38102a7c3c1e255f527ef01e7e1bf66ce315b8914f5b6305d8db8f53d56a1f。用 llvm-objdump-18 -d --no-show-raw-insn 从 GUID 引用跟踪 LocateProtocol、输出指针、全局缓存或栈槽、LDR、BR/BLR，再反查 B/BL 调用者。以下 PE 地址及槽位均为十六进制。只给出可定位的静态调用下限，跨函数别名、间接跳转和真实执行频次未穷尽。
- Mu 的 PlatformPei.c 交接 GUID 为 3a06e1e8-61f6-11eb-bbed-4b476e2ff6a7，载荷是地址。Env 2bf8–2c60 取 HOB+18，浅复制 0x138 字节后以 0389b776-625f-11eb-83be-c741a913de34 发布。按 B-122 换算，uefi_b.img 文件偏移 0x400e8 为版本 0x10002 加 38 个地址。不能把 HOB GUID 当协议 GUID，也不能复制地址后调用。下表 SEC 列为同一镜像的文件偏移。

#### UFSDxe 配置路径

3e38 → a3e0 → a414 → a34c → a360 → b048。首次初始化 b0c0 → 18808 先填 0x1c 字节默认配置。b100 检查 20dec，有需要时 b110 → 18888 向 20df0 写配置。188e0 定位协议，缓存位于 21420。下列槽位共核对 10 处 LDR 和 BLR 指令对，调用后均检查 W0 返回值。

| DTB 槽 | UFSDxe 调用点 | SEC | 由参数、数据和实现推断的用途 |
| --- | --- | --- | --- |
| +30 | 18940、18a1c、18a70、18ac4 | 16180 | X0 为节点输出、X1 为路径。查 /soc/storage/ufs%d 和下述三个子节点。SEC 还依赖已初始化的树上下文 |
| +a8 | 18964 | 273b0 | reg，容量 8 字节，按 4 字节读取。控制器 0 要求首单元 0x01d80000，未见比较第二单元 |
| +c8 | 189cc、189ec | 27350 | 单字节 FUA_Value、LinkStartupRetryCount，写配置 +14、+15 |
| +58 | 18a40、18a94、18ae8 | 269d8 | timeout_values 的 ww 容量 8 写 +0c，init_speed_params、perf_speed_params 的 bbbb 容量各 5 写 +0、+5。格式按属性顺序解析，不可把容量 5 当作五个字段 |

- 本地 xbl_config_b.img（SHA-256 1f7a97e17ce3d62648f1fd7a3ee2e76b91597ad79ecbe68e30d067da7e2926c8）中偏移 0xcb18、0x13b30 两个 FDT 均可用 dtc -I dtb -O dts 解码。两者 /soc/storage/ufs0@1D80000 的 reg 为 0x1d80000、0x7000。路径省略单元地址时需处理唯一匹配，不能任取同名前缀。两份的 FUA、重试为 1、5，超时为 2500000、30000000 微秒，两组速度依次为 EnableHighSpeed、NumGears、NumLanes、Rate，值 1、5、2、2。与常规默认值吻合。21428 为 0xf 时 18850 和 18af8 附近有挡位特例。不能据镜像确定开机选了哪棵树。
- 定位或读取失败可返回 5，基址不符返回 2。b114 失败跳到 b120，成功才置 20dec，二者均继续 10e34。失败不保证回滚早先的字段写入。主机模型应分别测试缺协议、空子槽、错基址、缺属性、属性错序、部分写入和重试。缺协议能进入后续初始化不代表缺方法安全，也不证明默认值可完成读盘。

#### Kernel 子表与电源通知

- UFSDxe 3ccc → 8550，1.5 路径在 85a0 调 Lock+08 创建 UFS_DRVR 递归锁。1538、1570 等经 860c、8640 取放。应补测此八字节名字和初始化失败。86cc–8724 批量复制指针本身不算方法调用。
- 设备 WLUN 打开后的注册路径 4648–4654 → 8530，Kernel+40 → MpCpu+58 → RegisterPwrTransitionNotify，X0 为 4758，X1 为 1f630 保存的句柄。包装器只检查 Kernel，未检查 MpCpu 或该方法是否为空。注册返回错误时 465c–4670 记录后也经 3e0c 返回成功。缺槽不能等同于显式返回 EFI_UNSUPPORTED。4758 对事件 1/2 分别走 a9fc/aa34（时钟门控与恢复）。只能在主机记录事件和参数，不能执行这些地址或虚报注册成功。
- 其余子表按 Mu EFIKernelInterface.h 解读。下列均为可见调用路径，不代表必须让这些驱动一起运行。

| 子表 | 调用证据及范围 |
| --- | --- |
| MpCpu +40 | RpmhDxe 167c、SdccDxe 3c98 同用 +58。ClockDxe d970 → 2ab4 → 2ac8 调 +10 MpcoreInitDeferredCores，传掩码 0，不能假定为无操作 |
| Interrupt +08 | IPCCDxe 31bc–3234、SSRDxe 7d0c–7d84 见注册、屏蔽、解屏蔽、配置。IPCC 调用点含 3aa0、3b54、2d14、2d0c |
| Thread +18 | IPCCDxe 3a68、3aa8、3a84、3a8c 涉及创建、恢复、绑核、分离。SSRDxe 7e2c–7ed8 涉及创建、恢复、退出、当前线程、睡眠、等待结束 |
| Event +20 | IPCCDxe 初始化、销毁、等待、通知，Smp2pDxe 3a70、3adc、3abc 初始化、等待、通知，SSRDxe 7da4–7e0c 另含限时等待和清除 |
| Timer +10、Sem +30、Spinlock +38、GetLibVersion +50 | 本次未追到 UFSDxe 直接调用，不等同于全链可删。SMEMLOCK 名称也不足以证明调用 Spinlock 子表 |

#### 其他 DTB 消费者

下表为定位点及跟踪到的槽，包含条件路径和封装函数。不能按 UFSDxe 四槽对其他驱动发布接口。

| 模块 | LocateProtocol | 槽偏移 |
| --- | --- | --- |
| HALIOMMU | 4268、51b8，两处缓存分开，51e4 已调用 | 28 30 58 98 a0 a8 b8 f8 |
| PmicDxe | 7650，例 12300 → 22d0c → 76b8 | 28 30 40 68 70 88 90 98 a0 a8 c8 e0 f8 |
| DALTLMM | 3120，经 7de0–7e04 | 10 30 38 40 78 80 90 a0 a8 |
| I2C | 2680，经 7564–7578 | 30 90 98 a0 c8 |
| Smp2pDxe | 3e6c，栈上接收，3e88 起 | 28 30 a0 f8 |
| SSRDxe | 1678，16a4 起 | 30 40 90 98 a0 a8 |
| SdccDxe | 45c8，4634 起 | 30 a0 a8 c8 |

**下一步**　先做独立主机消费者，使用合成节点和本地解析后的字段，无任何固件函数指针。分开验证配置结果、失败后的状态、通知注册拒绝与模拟成功后的上下文寿命。整链还要核实哪些前置模块可排除、HALIOMMU 与 SID 0x60 的归属、Clock/SCM/PlatformInfo 依赖以及映射缺口。保持交接 PCD 为 0，不加载原厂模块。

### B-127 · 独立 UFS 配置消费者与电源通知（2026-12-29）

仅在 Linux 用户态运行。tests/ufs_config 使用已有 Mu 源树内的 libfdt 和 B-125 的模拟锁。脚本先校验 B-126 的 xbl_config_b.img 全文件 SHA-256，按固定偏移和长度提取两份 FDT 到新的构建目录。不会把原厂二进制加入仓库。主机和 ARM64 Linux 模拟器使用同一组输入和断言。

从工作区根目录执行。输出路径必须未使用。使用系统 qemu-aarch64 时可省略前两行。

```bash
T=$PWD/build/tb520fu-dev/B125/tools/usr
export LD_LIBRARY_PATH=$T/lib/x86_64-linux-gnu QEMU_AARCH64=$T/bin/qemu-aarch64
bash work/tb520fu/tests/ufs_config/check.sh build/tb520fu-dev/B127-recheck
bash work/tb520fu/tests/kernel_sim/check.sh build/tb520fu-dev/B127-kernel-recheck
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

- config.c 仅接收本地方法地址。静态核对 0x138 字节表的 +0x30、+0x58、+0xa8、+0xc8 槽位和 0x1c 字节配置布局。方法签名是主机模型。按唯一节点匹配省略单元地址的路径，检查字段名、顺序、大小、字节序与输出容量。只覆盖 UFS0 的 ww 和 bbbb。五字节速度区只写前四字节。按 B-126 仅用 reg 首单元判定基址。
- exercise.c 对两棵树分别清空正常默认值后验证十次调用的结果，另测平台值 15 的挡位特例。所有负例仅修改内存副本。按调用序号 1–10 分别触发节点歧义、错误基址、FUA 宽度错误、重试属性缺失、超时节点缺失、属性错序、初始速度节点缺失、挡位缺失、性能速度节点缺失、速率缺失。各次失败均可重试，第 11 次用完整树成功。成功后缓存命中。attempt 保留部分结果，active 只在全部成功时提交。这是主动增加的隔离，不能推断原厂有同样的回滚语义。
- power.c 克隆 B-125 的本地表，独立增加 MpCpu +0x58 注册及 +0x60 注销，后者用于模型清理。仅允许一个活动实例。显式拒绝注册时 attach 返回 EFI_UNSUPPORTED，设备上下文仍存活，需要 detach。缺槽时直接拒绝。回调只记录 OFF/ON，不执行硬件操作。通过同名 UFS_DRVR 递归锁别名嵌套进入，切换虚拟所有者后再验证释放平衡。通知在途时禁止拆除与重入。注销失败保留上下文，成功后拒绝迟到事件，重新绑定不写旧对象。
- 两份原厂树、十处失败及恢复、通知生命周期在 x86-64 GCC ASan/UBSan 与静态 ARM64 Linux QEMU user 下通过，输出一致。B-125 的 21 次执行及 32 项双系统回归通过。没有加载原厂 PE、发布真实协议或验证 DMA、真实多核并发、UFS 初始化和块读取。下一步仍需确认固件前置依赖与资源归属。

### B-128 · 原厂 UFS 前置模块裁剪与 SID 0x60（2026-12-29，离线审计）

**决策**　先把目标限定在发现整盘 LU0。28 个原厂模块中，优先评估移出 SdccDxe，再把 DiskIoDxe、PartitionDxe 延后到文件系统阶段。得到的是 25 个原厂模块的对照候选，含 UFSDxe 本身，不是能启动的最小集合。未改动 APRIORI、FD、映射或驱动。B-121 固件仍禁止引导。

#### 分阶段裁剪依据

对照 SteamOS 872db5c 的 tb520fuPkg/Include/APRIORI.inc、DXE.inc、docs/tb520fu-uefi-debug.md 及 tb520fu-y703-baseline.md。该项目 v8 遇到 WLUN NOT READY，v10 记录已到 UFS/FAT，保留了板级适配。该结果不能外推到本地未打补丁的组合。OnePlus 的 uefi-erhai.patch 同时注释 HALIOMMU 和 UFSDxe，不能用来证明只删前者也行。

| 目标或模块 | 裁剪判断与证据（本地 B-121 PE 的 RVA，十六进制） |
| --- | --- |
| 仅发现整盘 | SdccDxe 是另一条存储路径，与 UFS 共享多种协议标识，未找到 UFSDxe 需要它先发布的专有服务。DiskIoDxe、PartitionDxe 面向磁盘访问与分区发现。若使用 B-113 自有只读 GPT 消费者，可先不调度二者。标准分区句柄、FAT 和 ESP 文件访问阶段保留或恢复对应服务。现有离线前缀到 UFSDxe 截止，不含完整文件系统启动链 |
| 交接与平台 | EnvDxeEnhanced 及其 HOB、Kernel、DTB 契约仍未在固件满足。保留 SmemDxe → DALSys → HWIODxeDriver 和 ChipInfo、PlatformInfoDxeDriver。UFSDxe 18774 查平台，失败可在 187a8 直接读 0x01fc8004，不能拿失败回退当作无副作用替代。源码 RamManagerDxe 属于另外的内存管理问题，不计入 28 |
| 映射与时钟 | UFSDxe.depex 为 06 08（TRUE、END），实际 3d08 查 HWIO，3d2c、3da0 依次请求 +UFS_MEM_UFS 和 +UFS_MEM_ICE，成功后 3e14 进入 IOMMU，才到 3e38。17f28 查 Clock，错误可进入 17f6c 断言。保留 HALIOMMU 和 ClockDxe。不能用伪成功替代 |
| 电源与互连 | 保留 ULogDxe、CmdDbDxe、PwrUtilsDxe、NpaDxe、RpmhDxe、VcsDxe、ICBDxe 作为前置候选。Clock 在 ca3c、cac8、cb74、cf90 查多项服务。UFSDxe 10da4 → 18b44 经 18ba0 → 192bc 在 19308 查 NPA，涉及 /pm/ldob17/mV 等资源。失败可返回 4，但 10da8 已覆盖返回值，无法由继续执行推断电源可用。PmicDxe、SPMI、DALTLMM、I2C 暂不认定可删，也不能放行冷初始化 |
| 通信与诊断 | IPCCDxe 1530 发布，Smp2pDxe 3b74 查找、145c 发布另一协议，SSRDxe 2320 查找。ClockDxe e150 → e388 → e3d4 与 SSRDxe 317c 均查 3bfcf64d 前缀的协议，Clock 错误分支 e198 记录 QDSS glink init fail。两者均为消费者，未证实 SSR 是该服务提供者。三个通信模块可作为第二组隔离实验，须先排除电源、通知和异步回调依赖 |
| 安全服务 | ShmBridgeDxeLA 14dc、ScmDxeCompat 1538 发布的协议分别在 UFSDxe 12368、4484 等处查找。存在延迟通知和 RPMB 等条件路径，未证明全部属于普通 LU0 读取，也未证明可安全省略。暂保留 |

复核 B-121 原 FD（SHA-256 f386798f715f0f75ed1d7edd305f7b49ffce3d8211124046b75ef0ec42de8fca）。使用 stock_fv.py 的 audit、verify、dispatch 和 pushes，仅在内存从 40 个 APRIORI 项和报告程序中排除指定项，按原序复查每个剩余 DEPEX PUSH 的 GUID 字节是否仍见于更早 PE。保留既有 PcdDxe 自引用例外。下表数字只统计原厂 EFI。

| 排除项 | 剩余 | 新缺失的前序 GUID |
| --- | ---: | --- |
| 无 / 仅 SdccDxe / 再延后 DiskIoDxe、PartitionDxe | 28 / 27 / 25 | 均无 |
| 在 25 项上再移出 IPCCDxe、Smp2pDxe、SSRDxe | 22 | 无，尚未通过动态依赖验证 |
| 从原集单独排除 SmemDxe、SPMI、DALTLMM 之一 | 各 27 | 分别影响 DALSys 的 f4e5c7d0、PmicDxe 的 fa5f306b、I2C 的 ad9aec18 |
| 从原集单独排除 HALIOMMU、HWIODxeDriver、ClockDxe、NpaDxe 或 PmicDxe | 各 27 | 均无，展示此检查的盲区 |

这是字面量筛查，不能验证协议发布、依赖表达式的实际值、驱动返回状态或回调顺序。APRIORI 还可以绕过 DEPEX。不能把 22 项结果当成可用配置。

#### CPU 映射与 DMA 需要分别核实

- lapis_hob.compiled_map 校验 Sec.efi 与 FD 中 SEC 的表逐字节一致，得到 48 项。B-127 的 13b30.dtb 中 /soc/registermap 的 14 项 MemLabel、基址和长度全部匹配。SteamOS 和本地静态表均有 SMMU 0x15000000+0x200000。编译表和 registermap 均未覆盖 UFS 父区 0x01d80000+0x40000、GCC 页 0x00177000 及 QTB 两段 0x016f1000、0x016e1100。不能由此推断实际页表缺失，也没有证据要求访问 QTB。
- DALSys.efi 的 409f0 父项为 UFS_MEM_UFS_2LANE_G5_REGS，物理基址与预设地址同为 0x01d80000。子表 2b868 为 +0x4000、长 0x3000，2b880 为 +0x8000、长 0x18000。前者匹配 Android 的 HCI，后者覆盖范围大于 Android 的 ICE 单项 0x8000，另涉及 HWKM 区域。不能按整个父区放宽权限。
- HWIODxeDriver 14f0 发布 9e61de7c 协议。表 60d0 的 +08 → 13ec，经 DAL 句柄 +48 → 1608 → 1648。按加号查子表后 1704 → 1770。1798–17a0 在预设地址非零且 AlwaysMap 为零时可走 1888 返回预设值，否则 1810、1820 经 DAL 表 +70、+80 请求映射与信息。1c74 查询 AlwaysMap 失败时取零。DALSys 属性块 28650 附近的设备 0x02000070 和 28724 处记录与 AlwaysMap=1 相符，尚未验证实际属性选择或映射结果。
- UFSDxe 的 10d74 → 1832c 对控制器 0 仍返回固定基址 0x01d80000。17f70–17f80 有直接访问 0x00177074 的读改写路径。HWIO 返回非空并不保证固定地址及 GCC 页可访问。未观察到实际 GCD、页表或缓存属性。保持独占与诊断映射开关关闭。

#### SID 0x60 的证据边界

1. **固件声明**　B-127 的两份树都能读到存储参数，但偏移 0xcb18 的树没有 /soc/iort。偏移 0x13b30 的树有 26 个 IORT 节点，3 个实例、23 个具名客户端。118 条 SIDMappings 的 NumIDs 均为 1，110 条引用实例 1。唯一 OutputBase=0x60 的条目位于 NAMEDNODE_UFS_95MEM/SIDMappings/SIDMappings_0。DevObjectName 为 UFS_MEM，InputBase=0x03000000，Flags=0，OutputReference=1 指向 APPS_MMU500_SMMU_APP，BaseAddress=0x15000000、Span=0x80000。DeviceMemAddressSize=0x24，CacheCoherency=0。InputBase 不能用作 HCI 基址。仅凭存储节点存在无法选树。
2. **Android 交叉证据**　按 live.dtb 的 phandle 和 #iommu-cells 重算。apps-smmu 的 89 项直接引用中，仅 /soc/ufshc@1d84000 的 (0x51,0x60,0) 命中。两个 PCIe 节点的 4 段 iommu-map 只涉及 0x1400、0x1401、0x1480、0x1481。anoc_1_qtb 的 SID 范围包含 0x60，handoff-smrs 不覆盖它。Android 声明 dma-coherent、fastmap 和地址池 (0x1000,0xfffff000)，不能据此推断 UEFI 缓存一致性、恒等映射或 DMA 地址范围。Android 的 SMMU 主 reg、IORT Span、SEC 映射窗口长度分别为 0x100000、0x80000、0x200000，基址一致但用途不同。
3. **原厂消费路径**　HALIOMMU 151c 先发布协议，1524 才调用 5178，51b8 查 DTB Extension，51e4 查 /soc/iort，解析失败可返回 EFI_NOT_READY。因此看到协议不足以确认 IORT 初始化。UFSDxe 19198 定位，1920c 经 +08 取得子表。由 HALIOMMU b0b8 → 14d0 → b0d0 核对子表 +00、+40、+10 分别指向 15e8、2098、16e8，匹配 UFSDxe 19160 创建、191dc 配置、19230 绑定 UFS_MEM。绑定路径包含寄存器写入分支。EnableUfsIOC=1 是配置值，不能证明 CB 所有权。禁止为验证假设执行绑定。
4. **仍缺证据**　两套描述一致指向 UFS。B-117 未启用 MMIO 采样，手头没有二次引导时的有效 SMR、S2CR、CB、同 CB 共享者、页表范围和 DMA 缓冲归属。未确定是否有固件仍持有队列。不能认定空闲、旁路、独占、可重绑或可引导。下一步可单独做离线 IORT 与 DAL 表一致性检查、模拟协议已发布但初始化失败、预设地址无映射及多重 SID 命中等拒绝路径。保持 PCD=0 和现有固件不变。

复核关键声明时，从工程根目录使用 B-127 已校验样本。以下只读文件，不访问设备。

```bash
tree=build/tb520fu-dev/B127-verified/13b30.dtb
client=/soc/iort/NAMEDNODE_UFS_95MEM
sid=$client/SIDMappings/SIDMappings_0
smmu=/soc/iort/APPS_MMU500_SMMU_APP
fdtget -t s "$tree" "$client" DevObjectName
fdtget -t x "$tree" "$sid" OutputBase "$sid" OutputReference "$smmu" phandle "$smmu" BaseAddress
fdtget -t x inputs/tb520fu/device-dump/live.dtb /soc/ufshc@1d84000 iommus
```

### B-129 · 离线 IORT、HWIO 与裁剪验证器（2026-12-29）

只使用本地保存的原厂分区、Android 设备树和 B-121 构建目录。运行 Linux ELF 和 Python，不生成或执行 EFI。以下命令从工程根目录执行，输出目录必须是新路径。

```bash
T=$PWD/build/tb520fu-dev/B125/tools/usr
LD_LIBRARY_PATH=$T/lib/x86_64-linux-gnu QEMU_AARCH64=$T/bin/qemu-aarch64 \
  bash work/tb520fu/tests/ufs_config/audit.sh build/tb520fu-dev/B129-recheck
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

#### 原厂选树和路由

- tests/ufs_config/iort.c 按本版固定布局验证 B-127 的两棵树。顺序正反均只选到偏移 0x13b30 的树，无合格树、重复候选、截断均拒绝。校验 26 个节点、118 条映射及 110 条 apps 引用。对同 SID、保守掩码别名、错误引用、映射数、缓存属性等 11 种变异逐项拒绝。掩码推断仅用于保守排除，未证明固件解释高半字的方式。
- 重算 live.dtb 中 89 项 apps 直接引用和 4 个 PCI 输出范围。注入 UFS 非零掩码和 PCI 输出冲突，均被拒绝。复用 tests/ufs_diag.c 的合成寄存器用例覆盖共享 CB、多重命中、翻转与忙队列等状态，未使用设备 MMIO。
- 当前 Mu 66421cb 的 QcomPkg/Drivers/IortDtDxe/IortDtDxe.c 对首个头部有效的 FDT 调用 ModifyDtIort，尝试将 UFS CacheCoherency 改为 1 并返回。原厂存档值为 0。SteamOS 872db5c 在 DXE.inc 列出该驱动，未据此推定它一定在 HALIOMMU 之前运行。B-121 拒绝包含该模块，本验证器不改原始属性。分区内候选顺序不能当成运行时 XBL_DT 的内存顺序。

#### 编译产物和服务依赖

- tests/lapis_ufs_audit.py 复用 stock_fv.py 的固定输入及分发检查，读取已打包的 DALSys 数据，核对 26 个子区、父区、终止符和属性目录。静态 AlwaysMap=1。14 项 XBL 寄存器区间与 48 项 SEC/FD 表对应项匹配。SMMU 在表内，HCI、ICE 和 GCC 页无静态覆盖。对已发布但未完成 IORT 初始化、仅有预设地址、覆盖差一个字节等用例均保留阻断。即使合成表完整也不授予 DMA 所有权。
- 28、27、25、22 项四种原厂模块组合仅做内存回放。新增八条已审计的 UFSDxe 查找关系，核对指定提供者的 GUID 位置及前序关系，另测三条 DEPEX 删除反例。检查能抓住删除指定提供者或顺序错误，不能捕获所有间接调用。25 项仍是整盘探测候选，22 项仍缺异步依赖证据。
- 原厂完整卷中 GlinkDxe（7942a7eb-b7d5-4e2e-b908-831e4de55b58）在 0xd068 引用 3bfcf64d-00cd-41cb-bea5-a76c3a243ded，0x152c–0x1550 存在安装路径。SteamOS APRIORI 第 41 行 UFSDxe、第 51 行 GlinkDxe。后者不在 B-121 前缀，不能假定 Clock 的 QDSS 或 SSR 早期请求会成功，也不能靠保留 SSR 来提供 GLINK。未调整调度顺序。

#### 结果与边界

x86-64 ASan/UBSan 与 ARM64 Linux QEMU user 的配置、IORT、模拟诊断三组输出分别一致。Python 双系统回归 38 项通过。static.log 最后一行的 Runtime blocked 是预期结果。复查 B-117 的 report.bin 为 MMIO SKIP，尚无该次二次引导的活跃页表、SMR/S2CR/CB 共享关系和在途 DMA 证据。不能把离线通过解释为可安全挂接 UFS。保留 B-121 的不引导限制。

### B-130 · SEC 会改变待观察的 SMMU 路由（2026-12-29）

**时间边界**　ReadyToBoot 的 before 只早于 LU0 枚举，晚于 SEC 和此前全部 DXE 初始化。即使将来看到 UNMATCHED，也不能据此断言 XBL 没有配置 SID 0x60。禁止用现有 B-121 镜像验证。仅让诊断应用只读，不能保证整个固件不改 SMMU。

- SteamOS 872db5c 的 tb520fu.dsc 第 34 行包含 LanaiPkg.dsc.inc。本地 Mu 66421cb 同名文件第 75 行绑定 Lanai PlatformSecLib。以本地实际链接表和 FD 为准，不外推 SteamOS 发行镜像。
- 本地 SecEntry 经 PlatformInitialize 调用 ArmSmmuDetach。B-121 Sec.efi 中 0x10dc 起的四个保留值为 1c00、1c01、1c04、1c06。0x10fc 查询 SMMU 区，失败跳过。若成功，按 SMR 掩码判断保留流，0x11d8、0x11e4 依次调用 Gr0Write 设置 FAULT 并取消有效位。未被保留的上下文还有清理 TTBR0/1、TCR 等路径。已核对 FD 中 [0x10dc,0x1328) 与 Sec.efi 及 B-117 打包记录所指的 B-116 FD 逐字节一致。未证明哪条分支曾在设备上执行。
- 用本地库的 SkipStream、DetachAll 原始选择逻辑，替换所有 I/O 为内存数组和调用计数。精确 SID 60、CB3 无共享时，模拟 S2CR=20003、SMR=60 且触发释放。与显示共用 CB3 时流仍被移除，CB3 保留。掩码 1c60 同时覆盖显示时流也保留。空表仍遍历释放，构造 17 个重复显示匹配时只保留前 16 个不同 CB。后两项为边界模拟，不代表硬件现状。
- scripts/audit-lapis-log.py 只读单组 LPR2，复用原恢复器。多组、损坏或截断拒绝，缺映射、忙队列、共享、前后变化、无 LU0 等报告异常。退出 0 只代表所列字段一致，1 表示观测缺失或异常，2 表示格式或输入错误。没有启动编号，须另存镜像哈希、启动时间、原始导出及其哈希。B-117 旧文本无 LPR2，明确拒绝。不能从日志推算活跃 CPU 页表、IOVA、软件所有者或证明 DMA 静止。

从工作区根目录运行，输出目录须不存在。只编译 Linux 主机与 ARM64 用户态程序，不执行固件。

```bash
T=$PWD/build/tb520fu-dev/B125/tools/usr
export LD_LIBRARY_PATH=$T/lib/x86_64-linux-gnu QEMU_AARCH64=$T/bin/qemu-aarch64
bash work/tb520fu/tests/ufs_config/replay.sh build/tb520fu-dev/B130-verified
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
# 单次启动的离线导出
python3 -B work/tb520fu/scripts/audit-lapis-log.py /path/to/console.bin
```

x86-64 ASan/UBSan 与 ARM64 QEMU user 的 13 组合成记录逐字节一致。14 组合法 CRC 变异、5 组 SEC 对照、43 项 Python 回归及 B-129 全套离线审计通过。记录由原 snapshot 和 retain 生成，介质、回调及 GPT 结果均为合成。

**上机前阻断**　现有 FV 驱动没有提供 MMIO LoadOptions 的调用者。仅重跑旧镜像仍无法取回 SEC 前状态。后续板级工作须在任何清理前核实当前 EL、CPU 映射和读取许可，区分交接原貌、SEC 后、厂商初始化后及读盘前后。未明确访问权限的区域跳过，未明确在途 DMA 与共享关系前不得清理或接管。仅增补 SID 白名单不能解决共享、掩码和其余 CB 的归属问题。本轮未接入固件，未动原厂驱动和设备。

### B-131 · 清理前的 SID 0x60 和共享 CB 只读诊断（2026-12-29）

**仅离线验证。** 独立核心位于 firmware/dualboot/presec.c，不在真实固件构建路径内。没有调用原厂调度器、移植补丁或接管硬件。presec.obj 只供 ABI 检查，virt.elf 只供 QEMU virt。两者均不可用于平板引导。

#### 采样位置及接口

本地 Mu 66421cb 的 SiliciumPkg/Sec/AArch64/ModuleEntryPoint.S 建栈前调用 Lanai 的 PlatformAssemblyInitialize（本版直接 ret），清栈后进入 SecEntry。Sec.c 写入异常向量后进入 SecMain，在串口、内存和 HOB 初始化前调用 PlatformInitialize。将来需要在该调用之前采样。更早放在清栈前可能丢失记录，更晚则可能只看到清理结果。

- pre_capture 使用独立、不重叠的调用方缓冲和相对偏移读取接口，未绑定物理地址。输入含非零轮次、EL1/EL2、已获准范围与 GR0/CB 两级许可。拒绝不支持的几何、扩展流 ID、无效值、拒读和两轮差异。两轮一致仍不能排除中间变化。
- 记录 CR、ID0/1/2、GFSR、最多 128 个 SMR 和有效项的 S2CR。仅唯一翻译命中、有独立许可且窗口覆盖时读取目标 CB 的 SCTLR。不会读 TTBR、清故障、重配路由或写入寄存器。无 CB 授权时可报告 ROUTE_ONLY。共享计数排除 bypass、fault 和无效项，保留掩码、所有实际同 CB 槽及显示保留列表命中数。只要有同 CB 流就不应假定独占。
- LPS1 小端 1096 字节，末尾 CRC32。presec_log.h 提供后期转为单独 LPR2 三副本的接口。模拟仅写主机内存。解码器重算摘要，校验预期轮次、长度、内外状态和 CRC，拒绝多组、截断、读取中断和矛盾记录。轮次由调用者提供且必须跨启动更新，CRC 不提供来源证明。现有 ReadyToBoot 日志和旧 B-117 文本不能充当前置快照。

#### 归属和清理对照

tests/ufs_config/iort.c --catalog 枚举本机存档 XBL 110 项、Android 89 项直接引用及 4 项 PCI 映射。XBL 高半字按保守掩码列出候选。下表的 CB3 和槽均为模拟值。LanaiMDP 表示是否匹配清理保留列表，和静态设备名称分开判定。

| 合成路由 | 静态证据 | B-130 原选择逻辑模拟 |
| --- | --- | --- |
| 精确 0x60 独用 CB3 | XBL UFS_MEM、Android ufshc@1d84000 | 路由失效，CB3 进入释放路径 |
| 与精确 0x1c01 共用 | XBL Display、Android smmu_sde_sec_cb | 0x60 消失，CB3 保留 |
| 与精确 0x1c03 共用 | XBL Display，未命中 Lanai 四项 | 两条路由都失效，CB3 进入释放路径 |
| 与 0x1c00 掩码 2 共用 | XBL Display、Android smmu_sde_unsec_cb | 0x60 消失，CB3 保留 |
| 单条 0x60 掩码 0x1c60 | 同时覆盖显示 | 流保留，不能当作 UFS 独用 |
| 额外同 CB 流 0x200 | 两份表均无匹配 | 解码标 unknown，不猜测软件所有者 |

#### 复现与结果

从工作区根目录运行，使用新输出目录。复用 B-129、B-130 固定输入及工具链。

```bash
out=build/tb520fu-dev/B131-final
bash work/tb520fu/tests/presec/check.sh "$out"
python3 -B work/tb520fu/scripts/read-presec.py "$out/console" "$out/host.txt" --epoch 77
python3 -B -m unittest discover -s work/tb520fu/tests -p 'test_dualboot*.py'
```

- x86-64 ASan/UBSan、ARM64 Linux user 回放的记录和 LPR2 导出逐字节相同。合成记录 SHA-256 为 bf09c64854e0c763f50abbe016ee8b0ef8695bb1d33073c447acbf7eb22c5fbe。ARM64 COFF 无未解析符号。QEMU virt 裸机 EL1、EL2 串口均输出 PASS 后停在 WFI，由测试脚本超时结束。
- 512 KiB 合成窗口在目标页前截止时读取 18 次，目标 CB 零读取。覆盖目标页后共读 20 次，含两次 SCTLR，逐字对比无修改。另测最大 128 槽、127 个同 CB 流、拒读、变化、跨轮、校验损坏与三副本恢复。Python 双系统回归 50 项通过。
- **实机边界**　真实板级 EL、映射属性、读取权限、CB 与 DMA 在途状态仍未知。XBL 记录的 SMMU 范围 0x80000 与本地 SEC 表 0x200000 不同，不能用较大静态范围替代授权。真实接入仍暂停。不得以旧 FD、合成输入或保留列表作为接管依据。下一阶段需要受控板级采样入口、跨初始化留存和不执行原清理的诊断返回路径，现有 B-121 仍禁止引导。

### B-132 · 独立诊断的导出和停止路径（2026-12-29）

从工作区根目录执行 `bash work/tb520fu/tests/presec/stage.sh build/tb520fu-dev/B132-verified`，使用新的输出目录。脚本先跑 B-131，再构建仅供 QEMU virt 的独立 ARM64 ELF 和 x86-64 ASan/UBSan 对照。没有链接板级固件、原清理库、复位或存储驱动。ELF 不可用于平板。

- 读取虚拟 CPU 的 CurrentEL 和相应 SCTLR，测试入口只接受本模拟机的 EL1/EL2、MMU 关闭条件。未授权路径的读回调计数为零。随后只对测试程序自有 RAM 数组授予模拟访问。依次检查不支持的几何、轮次错配、篡改槽位、保存空间少一字节和完整记录。失败用例只在测试程序内继续下一项，不执行任何真实初始化。
- 合成 SID 0x60 与 0x1c03 共享 CB3。EL1、EL2 均输出三副本和 LPS1 STOP 后进入 WFI，超时由主机结束。串口各 12490 字节，轮次 79，解码均得 SHARED、一个同 CB 流且归到 XBL Display 候选。EL1 和主机输出 SHA-256 均为 b6ff75dd926d5383f1321d05c2f145390c6ff134d88eee3999a1b118dcd15610。EL2 保留实际模拟异常级，校验值随之改变。50 项 Python 双系统回归通过。
- **真实板级边界**　虚拟 UART、RAM 和 WFI 只适合模拟。真实固件接入仍暂停。设备验证需要先核实板级接入时的异常级、当前页表和访问许可、可保留缓冲区以及不经过清理的安全返回条件。不得把 WFI 当作平板退出方案，不得将模拟许可直接移植或用旧诊断 FD 代替。没有生成可上机的镜像。

### B-133 · 板级 SEC 只读路由诊断（2026-12-29，实测见 B-134）

本次允许真实 UEFI 接入。仅 `--presec` 使用独立的 Lanai/Mu SEC 构建副本，不改变默认固件、现有开发树或 B-121 原厂实验配置。镜像在 `build/B133-verified/B133-presec.img`，1,777,664 字节，SHA-256 为 `546eadbbabcd160fe21f232e481ea385bd531fc29841137399e7f18e3b040fa2`。仅供本机无损临时引导。禁止刷写，不含原厂 UFSDxe 或独占接管驱动。

#### 实际执行路径

1. 在独立 FV 工作区复制 Mu 66421cb 的 SEC，核验关键输入。移除对 PlatformSecLib 的链接，将本版 Lanai 的空汇编初始化替换为 nop，在 SecMain 中原 PlatformInitialize 的位置调用 LapisBefore。此时已经建栈并设置异常向量，还未初始化 HOB 与 DXE。省略整个 ArmSmmuDetach 路径。后续继续既有内存、显示与菜单初始化。
2. 仅读 EL1/EL2 且 SCTLR.M 清零时的 SMMU GR0。限定 0x15000000 首个 4 KiB 页内的 CR、ID0/1/2、GFSR、SMR 和有效项的 S2CR。两轮对照，最多 128 项。未授予 CB 寄存器权限，不读 SCTLR_CB、页表基址、UFS 控制器或磁盘。EL 或 MMU 条件不符拒绝采样。仅当同级同步读异常的 ELR 精确指向探测 load 时返回拒读，其他异常走原路径。不能排除异步 SError、总线挂起或保留原映射后影响后续 DXE 的风险。
3. 内存初始化完成后通过 1120 字节 GUID HOB 交接元数据和 LPS1。ReadyToBoot 校验 HOB、构建标记和 CRC，显示最多八个同 CB 槽，完整槽表通过 B-118 的 LPR2 追加到已有 ramoops console。仅写预留诊断内存，不覆盖已满或环形日志。记录不可用时以屏幕为准。若无法早期读取则可能没有可解码记录。此配置不执行原 UFS ReadBlocks 检测。
4. 屏显约 8 秒。沿用 B-117 已核验的重启专用 FAT，菜单唯一项 Restart to Android，配置 5 秒倒计时。返回行为仍需实测。未使用 B-132 的 WFI 停机路径。

#### 构建和验证

工作区根目录运行，以下各输出路径须为新目录。每次构建生成新标记，打包同一 FD 使用相同输入。

```bash
b=build/tb520fu-dev
t=work/tb520fu/tests
bash "$t/build_diag_fd.sh" "$b/dual" "$b/B133-b" --presec "$PWD"
bash "$t/presec/board.sh" "$b/B133-b" "$b/B133-sim2"
bash "$t/presec/pack.sh" "$b/B133-b" build/B133-verified
python3 -B -m unittest discover -s "$t" -p 'test_dualboot*.py'
```

- DEBUG FD SHA-256 `c048af5a5adad2e6497b196b6c5344593571d9f77e92f1748aee9478d04c0211`。压缩 FV 676696 / 3145728，解压 FV 3698688 / 4194304。解包复核 FD 入口 0xa838、向量 0xa200 到 0x1020、唯一采样 load 0x1004、SecEntry 的 DIR64 重定位和 SEC 代码，未链接清理库。BootShim、DTB、UNXNFAT1 与 B-117 相同，解压 FAT 只含菜单配置。两次打包一致，旧基线哈希未变。
- 50 项 Python 回归和旧诊断编译通过。QEMU virt 的 EL1、EL2 在模拟 RAM 上使用相同探测汇编，非对齐同步读异常恢复成功。AAVMF 用合成 HOB 验证截断、错误长度、ReadyToBoot、屏显、模拟 console 和报告 CRC。未在虚拟机执行整块联想固件。仿真 CB3 与 0x1c01 为测试值。
- 实测前记录当前 boot_id 和 pstore 基线，确认设备身份、电量、槽状态及 Windows 副本 SHA。建议录像。识别 `TB520FU / PRE-SEC` 和 `Build e824aae2`。本构建标记用于筛选镜像，同一镜像多次启动仍须核对 boot_id 和日志来源。ROUTE_ONLY 为唯一翻译路由且未采 CB 控制寄存器。即使 peers 为零也不证明独占。NONE、MULTIPLE、GLOBAL_FAULT、DENIED、CHANGED、GEOMETRY 均需单独记录，不能作为接管依据。
- 重启后保存原始二进制 console，单组记录用 `python3 -B work/tb520fu/scripts/read-presec.py /path/to/console.bin build/tb520fu-dev/B132-verified/check/host.txt --epoch 0xe824aae2`。多组记录先核实来源，不默认取最后一组。

### B-134 · 首次实机捕获清理前路由（2026-12-29）

使用 B-133 已核验镜像临时启动。设备为 lapis，B 槽成功，快照 none，电量 100%。用户拍到 PRE-SEC 屏显并用音量键暂停菜单。随后 PixelOS 1795845872 B 槽启动完成，boot_id 已改变，ADB 和 su 正常。倒计时自动返回未验证。无刷写、无独占接管。

**照片直接证据**　Build e824aae2，EL1，SCTLR 30d01988，Reads ec（236 次），failed offset ffffffff，ROUTE_ONLY，CR 00290406，GFSR 0。唯一命中 slot 0，SMR 80000060，S2CR 00000000，CB0。display alias、peers、Lanai display peers 均为 0。两轮可见路由一致，当前没有其他有效翻译槽共用 CB0。没有读取 CB 寄存器，不能判断上下文是否启用、页表归属或在途 DMA。没有做 LU0 读盘测试。

**推导**　ID0 低字节 6b 对应 107 个槽。按当前两轮扫描每轮 5 个全局读、107 个 SMR 读、每个有效槽一个 S2CR 读，反推每轮 6 个有效槽。ID1 60000047 对应 4 KiB 页、128 页全局区和 71 个 CB。按现有模型 CB0 从 0x15080000 开始，恰在 XBL IORT 的 [0x15000000,0x15080000) 之外。不能凭 SEC 的 2 MiB 静态描述符推定该页可访问。套用 B-130 选择模型，精确 0x60 不命中显示保留项，原清理路径会使该路由失效。本轮未执行清理，未证明清理就是未发现 LU0 的唯一原因。

**留存缺口**　屏显 Console record skipped。返回后 console-ramoops-0 为 2097140 字节，等于 2 MiB 减 12 字节头部。未找到 LPR2 标记或可恢复组。与满环保护一致，未记录当时的 sig、start、size，无法唯一判定拒绝分支。屏显仅支持上述摘要，无法重建其余五个槽。后续优先补充屏显全部有效槽和留存拒绝原因，保持满环不覆盖。

### B-135 · CB0 启用位、全部有效槽和 console 拒绝原因（2026-12-29，实测见 B-136）

独立镜像 `build/B135-verified/B135-presec.img`，1777664 字节，SHA-256 `bad100b64544c0a7ef33bf5c3588bf890cade6246d4ceffb595628a638d5a734`，Build c0ffa428。保留 B-133。仅临时引导，仍跳过原 SEC 清理，不接管或读写 UFS。

- 复查存档 live.dtb，/soc/apps-smmu@15000000 的 reg 首段为 0x15000000 + 0x100000，覆盖按 B-134 ID1 和 Mu ArmSmmuDetachLib/SmmuIo.c 算出的 0x15080000。该地址超出 XBL IORT 声明的 0x80000 范围。Android 映射与 Mu 原清理使用的 CB 寻址支持这个候选，不能保证 SEC 时访问许可。首次探测有异步异常或总线挂起风险。
- 仅 EL1、MMU 关闭、无全局故障、CR=00290406、ID1=60000047、107 槽、稳定唯一精确 slot0 SMR 80000060、S2CR 0、无共享时读取 CB0 SCTLR。只增读这一处 32 位地址，两次之间重扫 GR0 两轮。若仍有六个有效槽，预期共 474 次读。同步拒读或全一值保留路由并标 failed offset 00080000。前后不一致报 CHANGED。M=1 表示翻译使能，M=0 表示关闭。即便启用也不能证明 DMA 闲置、页表归属或独占许可。不读 TTBR，不写控制器。
- 完整采样显示全部有效槽（十六进制槽号、SMR、S2CR），超过 16 项时每行四项。显示 console 原始 sig/start/size、剩余及所需字节。FULL、RING、SPACE、BAD_SIG、BOUNDS、FRAME 等分别拒绝，仍不覆盖旧日志。屏显约 8 秒，拍摄整屏后等返回 Android。离线解码在 B-133 命令基础上使用 --epoch 0xc0ffa428 --all-slots。目录中的静态客户名称仅作候选。

复现使用 B-133 命令，将构建目录改为 B135-a、模拟目录 B135-final、打包目录 build/B135-verified。每次重新构建标记不同。FD SHA-256 为 be463b12b03fda7e4baee8c97772d5392a46cb04bcc34a5a44f7b0b74dc89506。主机 ASan/UBSan 故障注入覆盖拒读、控制位翻转、路由变化与掩码。QEMU EL1/2 验证 M=0/1、共享拒读、全一值、异常恢复与 EL2 跳过。AAVMF 检查 128 槽文本、满环不写、双槽输出、HOB CRC 和正常追加。Python 回归 50 项通过。镜像解包核验 SEC、同步向量、FD、DTB 和重启菜单通过，未在真机验证。

### B-136 · 实机确认 CB0 翻译关闭和六条有效路由（2026-12-29）

B-135 c0ffa428 临时引导，两次 fastboot 响应均 OKAY。EL1，CPU SCTLR 30d01988，474 次读取，failed offset ffffffff，CR 00290406，GFSR 0，ID0/1/2 为 4c017e6b、60000047、00005111。CB0 SCTLR 两次均为 0a9f00e0，M=0。两组 GR0 双轮快照校验一致。精确 SID 0x60 唯一命中 CB0，无共享槽，翻译在原 SEC 清理之前已关闭。原清理可以移除路由，保留路由本身不能恢复翻译。未证明控制器空闲、DMA 无主或可以接管。未读盘或写寄存器。

| 槽 | SMR | S2CR / CB | 静态候选 |
|---|---|---|---|
| 00 | 80000060 | 0 | UFS_MEM / ufshc |
| 01 | 80000540 | 1 | SDC2 / sdhci |
| 02 | 80000080 | 2 | SDC4，仅 XBL |
| 03 | 80021c00 | 3 | Display / sde_unsec，mask 2 |
| 04 | 80000040 | 4 | USB0 / dwc3 |
| 05 | 80000480 | 5 | CRYPTO / qcedev |

屏显 READY，sig 43474244，start=size=0x54390，剩余 0x1abc64，追加 0x30c0。返回后 console 长度 357456，记录起点及长度吻合。原始三份均未单独通过 CRC。相对恢复帧，排除副本标签后分别有 6、5、9 个字节不同。逐位多数恢复后 LPR2 与 LPS1 双重 CRC 均通过，原始照片与解码六槽一致。不能据此推断位差产生原因。PixelOS 1795845872 B 槽正常返回，boot_id 改变，ADB 和 root 正常，未独立确认菜单有无按键。无刷写、无独占。

### B-137　SEC 清理前 UFS 时钟与队列双采样（2026-12-29，待上机）

B-136 的六槽实测与旧日志复解一致。只有原有路由和 CB0 检查通过且 SCTLR 与 0x0a9f00e0 完全一致时才继续。M=0 仅说明此刻翻译关闭，无法证明 DMA 已停止或资源可交给 DXE。

- 参考 [SM8650 GCC](https://github.com/torvalds/linux/blob/master/drivers/clk/qcom/gcc-sm8650.c) 与 [UFSHCI](https://github.com/torvalds/linux/blob/master/include/ufs/ufshci.h)。先查 0x177004 电源域和 AXI、AHB、AGGR 分支。分支低两位均零或 bit31 置位保守跳过 HCI。0x177074 是 ICE 时钟，原厂 UFSDxe 17f70–17f80 的读改写不能据此解释为启动 HCI。此处仅记录读值。
- 两次连续采样，无等待。控制器 0x1d84000 查 CAP、VER、HCE，启用后看 HCS、IS、IE。MCQ 启用时不使用传统队列判据。传统模式记录两个 doorbell、两组 run/stop，末尾重读 HCE。PENDING 表示有未清请求，RUNNING 表示门铃为零但队列仍启用，STOPPED 仅表示当次门铃和运行位清零且 HCS 低四位置位。IE 不能证明繁忙。两个零样本不能排除瞬间传输、其他 DMA 或软件持有者。Delta 按寄存器索引标记差异，含未读哨兵变化。屏幕 Reads 沿用 SMMU 计数。
- HOB v2，保留 LPS1，新增 152 字节 HCI1 和独立 CRC，仍使用 LPR2 三份留存。同步访问异常可返回 DENIED，无法排除异步 SError 或总线挂起。无时钟、控制器或 SMMU 写入，不取描述符地址，不发命令，不运行 UFSDxe。保持 Android 返回菜单。
- 对照 SteamOS 链与本机原厂模块，复跑两棵 DTB 的四方法配置、失败重试、UFS_DRVR 递归锁和 MpCpu 回调模拟。IORT 26 节点 118 映射与 Android 候选指向 SID 0x60。25 模块仍仅为候选，Clock、SSR、HALIOMMU/IORT 初始化及 DXE 下 GCC、HCI、ICE 映射未证。即使读到 HCE=1 也不能直接复用队列。若 CLOCK 或 HCE_OFF，先核实启动阶段供电、时钟与复位依赖；若 PENDING、MCQ、状态变化或错误，继续阻止接管。

工作区根目录复现，构建和打包需使用全新输出目录。

~~~sh
D=work/tb520fu
B=build/tb520fu-dev
python3 -B -m unittest discover -s "$D/tests" -p 'test_dualboot*.py'
T=$PWD/$B/B125/tools/usr
LD_LIBRARY_PATH=$T/lib/x86_64-linux-gnu QEMU_AARCH64=$T/bin/qemu-aarch64 bash "$D/tests/ufs_config/audit.sh" "$B/B137-audit"
bash "$D/tests/build_diag_fd.sh" "$B/dual" "$B/B137-b" --presec "$PWD"
bash "$D/tests/presec/board.sh" "$B/B137-b" "$B/B137-sim-final"
bash "$D/tests/presec/pack.sh" "$B/B137-b" build/B137-final
python3 -B "$D/scripts/read-presec.py" after.bin "$B/B132-verified/check/host.txt" --epoch 0x3f164768 --all-slots
~~~

51 项 Python 测试通过。主机 ASan/UBSan、EL1/EL2 同步异常恢复、AAVMF HOB/CRC 和满 128 槽通过。模拟 PENDING → STOPPED，Delta 0x1000。初版超行，已弃用，最终版超过十槽时每行六槽。FD 编译与回拆校验通过，FVMAIN 余 3440 字节。最终 build/B137-final/B137-presec.img 共 1777664 字节，SHA-256 460867fdbb209ed50901521654feef499bae0743b45a758a07caafde040d2093，FD b97ca81af80100a3392ed311bf81172964fb717e41a93d1c16ce65396bc4b0db。仅批准临时引导测试，未上机。

### B-138　B-137 两轮临时引导实测（2026-12-29）

同一镜像 3f164768，两次均返回 PixelOS 1795845872 B 槽，boot_id 各异，ADB 和 root 正常。两轮均为 EL1，GFSR=0，六个有效槽一致，SID 0x60 只指向 CB0，无共享。未写分区，未接管。

| 轮次 | GR0 CR | CB0 | HCI A/B | console 偏移 / 总长 |
|---|---|---|---|---|
| 1 | 002d0406 | 未读 | SKIP / SKIP | 350920 / 363400 |
| 2 | 00290406 | 0a9f00e0，M=0 | CLOCK / CLOCK | 187368 / 199848 |

第一轮 CR 与白名单差 bit18，严格匹配提前返回，不能据此认定 CB0 改变。第二轮照片与日志吻合，SMMU 474 读，failed offset ffffffff。两次 GDSC=f822f800、AXI=00000001、AHB=80000003，AHB bit31 触发保守停止。AGGR、ICE 和 HCI 的全一值是未读标记。Delta=0 只说明采到的字段一致，无法判断 HCE、在途请求或 DMA 归属。两轮原始副本均为 0/3 独立 CRC 有效，逐位多数恢复后 LPR2、LPS1、HCI1 CRC 均通过。下一步先核对 CR bit18 与 AHB 硬件门控语义，不放宽保护、不强制开钟。

### B-139 · 精确 sCR0、AHB HWCG 门控与 VER 首读诊断（2026-12-29，待上机）

对照 Arm SMMUv2 规范（Arm IHI 0062D.c）、Linux `gcc-sm8650.c` / `clk-branch.c` 与 B-138 两轮原始记录，在保持纯只读且不改变硬件状态的前提下收紧并补充清理前诊断门控。

- **sCR0 精确白名单与稳定性保护**：B-138 两轮 `sCR0` 仅差 bit 18（`0x002d0406` 与 `0x00290406`），属于 `MemAttr[19:16]`，且两次 `MTCFG`（bit 20）均为 0；该字段复位值未规定，变化来源仍未证实。`presec_board.c` 收紧 `id0=0x4c017e6b`、`id2=0x5111`，仅允许这两个精确 `CR` 值进入 CB0 探测，抓取与二次稳定性校验均不屏蔽 bit 18，运行期翻转仍报 `CHANGED`。
- **AHB HWCG/CLK_OFF 门控与四路时钟复读**：B-138 第二轮 `AHB=0x80000003` 同时置位软件使能（bit 0）、HWCG（bit 1）与 `CLK_OFF`（bit 31）。`presec_hci.h` 将非 AHB 时钟分支收紧为必须 `bit0=1` 且 `bit31=0`；仅在精确观察到 `AHB=0x80000003`、`GDSC=0xf822f800`、`AXI=0x00000001` 时允许受保护探测，并在触及 HCI 前对 `GDSC..AGGR` 四路时钟二次复读（含 bit 31），任一抖动即报 `CHANGED` 退出。Linux 在 HWCG 下跳过停钟等待不能证明 SEC 阶段 MMIO 必然安全，同步异常保护仍无法排除异步 SError 或总线挂起。
- **VER 首读与屏显/解码扩展**：进入控制器时首读只读版本寄存器 `VER`（`0x1d84008`）；在 `AHB_AUTO_OFF` 路径下仅接受 `0x400` 或 `0x410`，否则立即报 `INVALID` 且不读 `CAP`/`HCE` 或队列寄存器。屏显增加 `MA`/`MT`、`AHB HWCG/OFF`、`at <offset>` 与 `CAP` 未读时的 `VER` 回显；`scripts/read-presec.py` 同步输出 `CR`/`MemAttr`/`MTCFG`、`AHB_HWCG_OFF` 与 `offset=`。

工作区根目录复现，构建、模拟与打包均须使用全新输出目录。

~~~sh
D=work/tb520fu
B=build/tb520fu-dev
python3 -B -m unittest discover -s "$D/tests" -p 'test_dualboot*.py'
for f in build/B138/after{,2}.bin; do
  python3 -B "$D/scripts/read-presec.py" "$f" "$B/B132-verified/check/host.txt" --epoch 0x3f164768 --all-slots
done
bash "$D/tests/build_diag_fd.sh" "$B/dual" "$B/B139-a" --presec "$PWD"
bash "$D/tests/presec/board.sh" "$B/B139-a" "$B/B139-sim2"
bash "$D/tests/presec/pack.sh" "$B/B139-a" build/B139-final
# 实机回收后解码
python3 -B "$D/scripts/read-presec.py" after.bin "$B/B132-verified/check/host.txt" --epoch 0x0b4e6a1f --all-slots
~~~

51 项 Python 双系统单测与 B-138 两轮记录解码通过。`board.sh`（`build/tb520fu-dev/B139-sim2`）主机 HCI ASan/UBSan 门控与故障注入、QEMU EL1/EL2 同步异常恢复与策略门控、AAVMF 128 槽满环屏显及 HOB/LPR2 CRC（`AHB HWCG/OFF`、`HCI A PENDING`、`HCI B STOPPED`、`Delta 00001000`）与主机 32 位 `CR` 逐位负例均通过。FD 编译与回拆通过，FVMAIN 剩余 `3440` 字节（`FVMAIN_COMPACT` `677680 / 3145728`）。最终产物 `build/B139-final/B139-presec.img` 共 `1777664` 字节，epoch `0x0b4e6a1f`，镜像 SHA-256 `4bd12848fa2e4de4b63ed121de9420ae360147d7e11d2d5fc8e2fefbfea5b54f`，FD SHA-256 `fe3b2f4eb07f1c0a5cc0d2dccb7c6229f6003cf22fe2bc341e03dee12a85468e`。DTB、只读返回 Android 菜单 FAT 与历史基线镜像哈希均一致。DMA 归属仍未知，保持纯只读，无刷写、无独占接管、未上机、未推送。

### B-140 · B-139 首次实机读通清理前 UFS HCI（2026-12-29）

使用已核验的 `build/B139-final/B139-presec.img`（epoch `0x0b4e6a1f`，SHA-256 `4bd12848fa2e4de4b63ed121de9420ae360147d7e11d2d5fc8e2fefbfea5b54f`）在 `HA2437CC`（`lapis`，`current-slot: b`，`unlocked: yes`，`snapshot-update-status: none`，电量 100%）无损临时引导一次，随后自动返回 PixelOS PRC `1795845872` B 槽（`boot_id` 由 `94e1a22f-4c29-4bc8-9441-6466c72d466e` 变为 `b71e532e-e129-4d45-af98-29e94816e42d`，ADB/su `uid=0` 正常）。Windows 临时副本已清理。无刷写、无寄存器写入、无独占接管。

- **SMMU 与路由**：EL1，`SCTLR=0x30d01988`，`Reads=474`（`0x1da`），`failed offset=ffffffff`，`CR=0x00290406`（`MA=9`、`MT=0`），`GFSR=0`，`ID0=0x4c017e6b`、`ID1=0x60000047`、`ID2=0x00005111`，`CB0 SCTLR=0x0a9f00e0`（`M=0`），六条有效路由（槽 `00..05`）与 B-136/B-138 一致，SID `0x60` 唯一指向 CB0、无共享槽。
- **GCC 时钟与 UFS HCI（A/B 两轮完全一致，`Delta=00000000`）**：
  - `GDSC=0xf822f800`、`AXI=0x00000001`、`AHB=0x80000003`（`AHB HWCG/OFF` 路径下访问 `0x1d84008` `VER` 及后续 HCI 寄存器无同步异常或挂起）、`AGGR=0x00000001`、`ICE=0x00004001`。
  - `CAP=0xf5c7031f`（支持 MCQ bit 30、32 传输槽、8 任务槽、64 位地址、加密）、`VER=0x00000400`（UFSHCI 4.0）、`HCE=0x00000001`（控制器已使能）、`HCS=0x0000010f`（`DP=UTRLRDY=UTMRLRDY=UCRDY=1`，`UPMCRS=1`）、`CFG=0x00000000`（**传统单门铃模式，未启 MCQ**）。
  - `IS=0x00000400`（仅 `UCCS`，无致命错误位 `0x71880`）、`IE=0x00000000`、`DB=0x00000000`、`TM=0x00000000`、**`RUN=0x00000001`（`UTRLRSR=1`，传输队列仍处于运行使能态）**、`TMR=0x00000000`（`UTMRLRSR=0`），两轮状态均为 **`RUNNING`**。
- **证据与校验**：现场屏显照片存档于 `build/B140/screen.jpg`（SHA-256 `33eb57341c3b651869e14862e02bafa8dc812432541a37650fcfc859e08672a8`），回读 `build/B140/after.bin`（`482875` 字节 = `0x72d7b + 0x30c0`，SHA-256 `e17bcb57eb55e623457626c8d1681df3d0707ebcb29b7aab3d774741f4f01340`，与设备一致）。原始三副本 `crc_ok=1/3`（`offset=470395`），解码通过 LPR2、LPS1、HCI1 三层 CRC，且 `build/B140/report.txt` 与照片逐字一致。
- **结论边界**：首次在实机 SEC 清理前直接证实 UFS 控制器处于 `HCE=1`、`CFG=0`（传统模式）、`HCS=0x10f`、`UTRLRSR=1`（`RUNNING`）的热移交状态，但两轮 `DB=0`/`TM=0` 与 `CB0 M=0` 仍不能证明 DMA 已排空或确定描述符环基址（`UTRLBA`/`UTMRLBA`）及软件所有者。继续保持独占关闭，下一步先在只读范围内核查描述符环基址及内存区域归属，并对照原厂 UFSDxe/DXE 交接前置条件。

### B-141 · 清理前 UFS 描述符环基址与 AHIT/UTRLCNR 实测（2026-12-29）

在保持纯只读的前提下，于 `presec_hci.h`（`HCE=1`、`CFG=0` 传统模式门控后）新增 6 个只读寄存器：`AHIT`（`0x1d84018`）、`UTRLBA`/`UTRLBAU`（`0x1d84050`/`0x1d84054`）、`UTRLCNR`（`0x1d84064`）、`UTMRLBA`/`UTMRLBAU`（`0x1d84070`/`0x1d84074`），升级 HOB v3（1320 字节）与 `HCI2`（200 字节）格式，`scripts/read-presec.py` 同时兼容 `HCI1` 与 `HCI2`。

- **离线验证与打包**：52 项 Python 单测（新增 `test_hci2_export`）、B-140 `HCI1` 日志回归、`build_diag_fd.sh`（`build/tb520fu-dev/B141-a`，epoch `0xf242ac76`，FD SHA-256 `493ee1f6a180ae904675c91b221f130f2ec260df4f016e39dcb0e7b5775d1203`，FVMAIN 余 `2928` 字节）、完整 `board.sh`（`B141-sim`，含 22 词故障注入、`UTRLBA` 差异检测、EL1/EL2、AAVMF 128 槽与 32 位 `CR` 负例）及 `pack.sh`（`build/B141-final/B141-presec.img`，`1777664` 字节，SHA-256 `97dba78dcef95489e5cf762e2f822fa05a0affb80d726f27e1b97a9d070f874f`）全部通过。
- **实机观测（`build/B141`）**：在 `HA2437CC`（`lapis`、B 槽、`unlocked=yes`、`snapshot=none`）无损临时引导并自动返回 PixelOS `1795845872` B 槽（`boot_id` 由 `b71e532e-e129-4d45-af98-29e94816e42d` 变为 `08db1937-74f1-4c9a-91f1-55aefc75dd19`，ADB/su `uid=0` 正常，Windows 临时副本已清理）。EL1、`CR=0x00290406`、`CB0 SCTLR=0x0a9f00e0`（`M=0`）、六槽路由与时钟/HCI 与 B-140 完全一致；新增 6 寄存器 A/B 两轮完全静态（`Delta=000000`）：
  - `UTRLBA=0x00000000:d2f34000`、`UTMRLBA=0x00000000:d2f35000`、`AHIT=0x00000000`、`UTRLCNR=0x00000000`。
- **内存归属对照**：对照 `tb520fuPkg/Library/MemoryMapLib/MemoryMapLib.c` 与本机 `live.dts`/`iomem.txt`，`0xD2F34000..0xD2F36000` 为两页连续 4 KiB 内存，位于 XBL/ABL 自身 `DXE_Heap`（`0xB8000000..0xD3000000`）顶端（低于 `hwfence-shmem@d4e23000` 与 `tz_merged@d8000000`，不在任何 `no-map` 协处理器或 TZ 保留区），与 UEFI 顶向下 `AllocatePages` 分配特征完全吻合；`AHIT=0` 证实未启用自动休眠，`DB=TM=UTRLCNR=IE=0` 且 `CB0 M=0`。
- **证据与校验**：现场照片 `build/B141/screen.jpg`（SHA-256 `ce4e6e011bee4f50814c7ad5598888a61732802dd353e24efc114d2bb08038b8`）与回读 `build/B141/after.bin`（`353163` 字节 = `0x532cb + 0x30c0`，SHA-256 `512af012dcd5228bd8c50a81f76e8b8a126a2af74b08afbb88e2023f862b8ee4`，`offset=340683`、`crc_ok=0/3`，三层 CRC 多数恢复通过）及 `build/B141/report.txt` 逐字一致。至此已满足安全只读热移交前置核查（对照 `onepluspad-2pro-macos` `firmware/ufs-loader/` 与 `TB710FU` 事务交接），下一步可在独立只读 DXE 诊断固件中按事务方式暂停并恢复原队列，验证 LUN 0 容量与实机 GPT 读取（零磁盘写入）。

### B-142 · 源码 UEFI 纯只读热移交实机读通 UFS LUN 0 与全部 GPT（2026-12-29）

参照 `onepluspad-2pro-macos/firmware/ufs-loader/`（`Transport.c`/`Stream.cpp`/`UfsDmaLayout.c`）与 `TB710FU` 事务交接，在独立 `--warm-gpt` 诊断配置中新增 `firmware/dualboot/warm_gpt.h` 及 ASan/UBSan 主机测试 `tests/presec/warm_gpt_test.c`（零磁盘写入，未编入任何 `WRITE` 命令；默认与 `--presec` 配置保持隔离，仅 `--warm-gpt` 开启 `-D LAPIS_UFS_DIAGNOSTIC=1` 映射 `UFS_GCC` `0x177000+0x1000` 与 `UFS_HCI` `0x1d84000+0x3000`）。

- **关键硬件发现与修复**：
  1. **Qualcomm Hypervisor（QHEE/Gunyah）`CBAR.TYPE=0` 拦截**：`B142-b` 在 `wg_smmu_detach` 最后一步写回 `CBAR[70]=0`（Stage-2）时触发同步异常（`PC +0x41b8` `str w2, [x8, w1, uxtw]`，调用点 `+0x35e4`）。修复为仅置 `CB70.SCTLR=0` + TLB 刷新并保留 VA64 Stage-1 旁路（`CBAR=0x10000`、`CBA2R=1`，与 `ShengUfs`/`onepluspad-2pro-macos` `UfsReleaseContext()` 一致），同时在主机测试中加入 `CBAR.TYPE!=0` 永久断言。
  2. **ABL 移交时 UFS 处于 `PowerDown`（`0x33`）**：`B142-c`（epoch `0xe39f1f39`，照片 `build/B142/screen_c.jpg` SHA-256 `102d1df08cbf0a184e152311fac0087c62134cb49186c4accfb004a9b8c02ffa`）首次走通全部 SMMU CB70 独占 Stage-1 映射、队列接管、`NOP OUT`、`READ POWER MODE` 与完整卸载恢复（`TD=OK`、`GFSR=0`），并实测抓到 `PWR=0x33`（`UFS_POWERDOWN_MODE`）导致 `CAP10` 返回 `SK=0x02`（`NOT READY`）。随后参照 `onepluspad-2pro-macos` `UfsBuildResumeActive` 加入无数据写入的 W-LUN `0xD0` `START STOP UNIT`（`PC=1` ACTIVE，唤醒 `0x33 -> 0x11`）。
- **最终实机验证（`B142-d`）**：`build/B142-d-final/B142-warm-gpt.img`（`1781760` 字节，epoch `0xe636d16d`，镜像 SHA-256 `9d685457cacafcd762013fd5bb0f4bb61997e0d799905c854c04cda08722ecb6`，FD SHA-256 `bae96e654c2a95bcf5fe2ee65e3d809fb50d2297c0768429859d5fb5fd30b261`）通过 52 项 Python 单测、主机 `warm_gpt_test` + `hci` ASan/UBSan、EL1/EL2、AAVMF 128 槽及打包回拆校验。在 `HA2437CC`（`lapis`、B 槽）无损临时引导后自动返回 PixelOS `1795845872` B 槽（`boot_id` 变为 `f98682a7-404b-411c-8432-8f583ec41c32`，ADB/su `uid=0` 正常，Windows 临时副本已清理）：
  - **`WARM PASS stage=ok TD=OK slot=0 cb=70 (0x46)`**、`FSR=0x00000400`、`GFSR=0`、`PWR 0x33->0x11`。
  - **`CAP10 last=0x03a107ff`（`60,884,991`）、`blk=0x1000`（`4096` B）、`PMBR=OK GPT1=OK ARR=OK GPT2=OK`**。
  - **全部 16 个原厂分区（`ent=32`、`esz=128`、`active=16`、`crc=0xd6208c1c`、`usable=0x6..0x03a107fa`）完整读出**，与 Android `/sys/block/sda`（`size=487079936` 512B 扇区 = `60884992 × 4096 B`、`sda1..sda16`：`proinfo`..`userdata`，`userdata` 起点 `0x005b21a8 = 5,972,392`）逐项吻合。
  - 现场照片 `build/B142/screen_d.jpg`（SHA-256 `b188f24eed30c034e167bb0cf07978efa8936f0667ec8786e1773eb0ab32147d`）与回读 `build/B142/after2.bin`（`256825` 字节，SHA-256 `4e5aa8606e750de528bd2227e222c010797583c7dc6c6e45c2a0a9b54fbb5596`，`offset=244345`、`crc_ok=0/3`、`status=0`，LPR2 多数恢复通过，`build/B142/report_d.txt`）逐字一致。
- **边界**：纯源码 UEFI 只读访问 SM8650 UFS 4.0 LUN 0 已实机打通，无需加载 28 个闭源原厂 DXE 模块；当前实机磁盘为原厂 16 分区布局（尚未划分 `macos_esp`），零磁盘写入、无刷写、未推送。下一步将 `warm_gpt` 验证过的 SM8650 传输与 SMMU 逻辑整合为可发布 `EFI_BLOCK_IO_PROTOCOL` / `FAT` 只读分片驱动（支持多扇区读取、在 `ExitBootServices` 干净停机与 `ShengUfs` 无缝交接），并实现板级启动分流菜单原型。

### B-143 · LapisWarm 实机规律同步与标准 SEC（ArmSmmuDetach=ON）实测通过（2026-12-29）

将 B-140..B-142 在 `HA2437CC` 实机验证过的全部 SM8650 硬件规律同步至生产候选只读驱动 `LapisWarm`（`firmware/dualboot/{sm8650_clocks.h,sm8650_queue.h,ufs_io.h,sm8650_stream.h,sm8650_stream.cpp,sm8650_warm.c}`），并新增未修改原厂 `LanaiPkg` SEC（`ArmSmmuDetach` 默认开启）的 `--warm-std` 独立实机验证配置。

- **LapisWarm 升级内容**：
  1. `sm8650_clocks.h`：引入 B-139/B-142 严格时钟门控（`LAPIS_AHB_HWCG_OFF = 0x80000003u`）及四路时钟二次稳定性复读。
  2. `sm8650_queue.h`：支持 ABL 移交时 `UTRLRSR=1`（`quiesceList` 先在绑定 SMMU 前清 `UTRLRSR` 暂停队列 -> `beginList` 清 `0x20` W1C 陈旧位 -> `endList` 在 `UTRLRSR=0` 下恢复原 `UTRLBA`）。
  3. `ufs_io.h`：新增 `static inline` `submitNoData`、`ufsNop`、`ufsReadPowerMode` 及无数据写入的 W-LUN `0xD0` `START STOP UNIT`（`PC=1` ACTIVE）唤醒 `ufsWakeActive`。
  4. `sm8650_stream.h` / `sm8650_stream.cpp`：升级至 4 页双根 L0/L1/L2/L3 SMMU 页表（仅映射 3 页私有 DMA 于 `1 GiB`）、活跃 bank ASID 冲突检查、兼容唯一 `SMR=0x80000060` 与已卸载 `SMR`（`VALID=0`）路径，以及 QHEE 安全的 `detach()`（不写 `CBAR.TYPE=0`，保持 VA64 Stage-1 旁路与 `CB70.SCTLR=0`）。
  5. `sm8650_warm.c`：使用 7 页 `EfiReservedMemoryType`（4 页表 + 3 DMA）、动态 `CTR_EL0` 缓存行清洗、`quiesceList -> mapStream -> beginList -> ufsNop -> ufsWakeActive -> capacityCheck`，并在 `ExitBootServices` 与失败路径下干净停机。
- **离线验证**：`build_sm8650_ufs.sh`（ASan/UBSan 队列/SMMU 单测，含 QHEE `CBAR.TYPE!=0` 守卫与 `SMR0=0x00000060 / S2CR0=0x00020000` 用例）与 `check_ufs_qemu.py`（AAVMF `LapisWarm.efi` + 4 KiB LUN 0 模拟盘、`READ CAPACITY(10)` 2 次、`READ(10)` 8131 次、零其他写命令、FAT32 挂载、菜单与接收器交接）以及 52 项 Python 单测全部通过。
- **未修改原厂 SEC（`ArmSmmuDetach=ON`）实机验证（`--warm-std`）**：编译 `build/tb520fu-dev/B143-std`（epoch `0x82a22f8b`，FD SHA-256 `de87611df787934c1a14b5b220800d0edf834e98fa4dd4c1fdb10f40891cb55b`，符号表确认链接标准 `PlatformSecLib` 与 `ArmSmmuGr0Write`/`ArmSmmuCbWrite`），打包 `build/B143-std-final/B143-warm-std.img`（`1781760` 字节，SHA-256 `2c1c86c97bfaeea15ad544cfcf25a9d62c445653c0efa7a67b36b5ce17bb4bb3`），在 `HA2437CC`（`lapis`、B 槽）无损临时引导通过并自动返回 PixelOS `1795845872` B 槽（`boot_id` 由 `f98682a7-404b-411c-8432-8f583ec41c32` 变为 `b69da8d1-87d2-4994-bc80-1e7a4d65cba4`，Windows 临时副本已清理）：
  - 回读 `build/B143/after.bin`（`389024` 字节，SHA-256 `9aaba2faece9808e79b238f0d674143b44116d6d3aa11f77b13ae84502d61cab`，`offset=376544`、`crc_ok=1/3`、`status=0`，存档于 `build/B143/report.txt`）：
  - 证实原厂 `ArmSmmuDetach` 将 `SMR0` 清 `VALID=0`（`SMR0=0x00000060`、`S2CR0=0x00020000`、`CR0=0x00290406`），`warm_gpt` / `LapisWarm` 的空槽重绑定路径一次通过：**`WARM PASS stage=ok TD=OK slot=0 cb=70`**、`FSR=0x00000400`、`GFSR=0`、`PWR 0x33->0x11`、`CAP10 last=0x03a107ff blk=4096`、`PMBR=OK GPT1=OK ARR=OK GPT2=OK`，16 个原厂分区（`proinfo`..`userdata`）全部校验通过。
- **意义与边界**：证实标准未修改 `LanaiPkg` SEC（无需保留 `--presec` 旁路补丁）+ `-D LAPIS_UFS_DIAGNOSTIC=1` / `LAPIS_EXCLUSIVE_WARM` 即可在 `HA2437CC` 实机无故障读写 UFS 4.0 LUN 0 并干净卸载恢复。零磁盘写入、无刷写、未推送。下一步进入 B-144：将 `LapisWarm` 接入板级双系统 FV 启动路径，并在实机无损验证 `LapisWarm`（或只读探测）到真实 macOS 27.3 `UniXNU` / `DarwinBoot` / XNU `ShengUfs` 的无缝 `ExitBootServices` 交接。

### B-144 · 板级内置 LapisUfsDxe（64 KiB 多块只读）接入与实机 APRIORI 验证通过（2026-12-29）

将 B-140..B-143 验证过的 SM8650 纯只读 UFS 4.0 热移交引擎正式接入板级 UEFI 固件卷 `tb520fuPkg`（`TB520FU_ENABLE_UFS=1` 可选开关，默认 `0` 保持 100% 隔离），并将传输层升级为单 PRDT **64 KiB 多块 `READ(10)`（16 扇区/命令）**，满足从 `macos_esp` 高速加载 `kernel.macho` / `.gpuaddon` / `scratch-data.img` 的需求。

- **多块 DMA 升级与生产 DXE 集成**：
  1. `firmware/dualboot/{ufs_io.h,sm8650_stream.h,sm8650_stream.cpp,sm8650_warm.c,lapis_ufs.c}`：新增 `UFS_MAX_BLOCKS=16`、`issueBlocks`/`transferBlocks` 与 `warmReadBlocks`；SMMU 4 页双根表扩展至 18 页 DMA（2 页控制 + 16 页 = 64 KiB 连续数据缓冲，共 22 页 `EfiReservedMemoryType`）。ASan/UBSan 队列/SMMU 单测与 AAVMF 回归（`READ CAPACITY(10)` 2 次、`READ(10)` 8131 次、零写命令、FAT32 与菜单交接）全通过。
  2. 新增纯 C 源码 DXE 驱动 `firmware/overlay/Platforms/Lenovo/tb520fuPkg/Drivers/LapisUfsDxe/{LapisUfsDxe.c,LapisUfsDxe.inf,LapisUfsStatus.h}`（零 SCSI `WRITE` 命令、零闭源原厂模块），经 `tb520fu.dsc`、`Include/APRIORI.inc` 与 `Include/DXE.inc` 的 `!if $(TB520FU_ENABLE_UFS) != 0` 接入，并在 `APRIORI` 中紧跟 `Fat.inf` 之后、早于 `UniXNURamDiskDxe` 与 `BdsDxe` 派发：
     - 检测到 19 分区双系统 `macos_esp`（含 FAT32 BPB 校验）时：发布只读 `EFI_BLOCK_IO_PROTOCOL`（单次最高 64 KiB 多块 `READ(10)`）、`EFI_PARTITION_INFO_PROTOCOL` 与设备路径，立即 `ConnectController` 挂载 FAT32，并注册 `EVT_SIGNAL_EXIT_BOOT_SERVICES`（`TPL_NOTIFY`，零内存分配）在移交 XNU `ShengUfs` 前干净停队列与卸载 SMMU CB70。
     - 未检测到 `macos_esp`（如当前 16 分区原厂 Android 盘）时：在完成只读容量、主备 GPT、数组 CRC32 及 16 块（64 KiB）多块 `READ(10)` 逐字节交叉校验后，干净卸载硬件并释放全部 22 页保留内存，向 EFI 配置表发布 `LAPIS_UFS_STATUS` 后返回 `EFI_SUCCESS`，无缝交还 `UniXNURamDiskDxe` 与 `UniXNU`。
  3. 独立回归确认默认 `TB520FU_ENABLE_UFS=0` 构建（`build/tb520fu-dev/B144-default-check`，FD SHA-256 `2780618f…`）不含 `LapisUfsDxe` 且不映射 UFS MMIO；52 项 Python 双系统单测全通过。
- **实机验证（`--dualboot-dxe`，`build/B144`）**：使用标准未修改 `LanaiPkg` SEC（`ArmSmmuDetach=ON`）与 `-D TB520FU_ENABLE_UFS=1` 编译 `build/tb520fu-dev/B144-dxe`（epoch `0xc1b0d94e`，FD SHA-256 `a2b1fdaf39afd348a253c408e3643566baf7dd084025e6062f64614db280c3cc`，`FVMAIN` 余 `2776` 字节，符号表确认标准 `PlatformSecLib` 与 `LapisUfsDxe` 位于 `APRIORI` 中 `Fat.inf` 之后），打包 `build/B144-final/B144-dualboot-dxe.img`（`1781760` 字节，SHA-256 `830f967e7a3724193254f0a99f168b313cb7cec0441d859196fd239fc9c19fe9`）。在 `HA2437CC`（`lapis`、B 槽）无损临时引导通过并自动返回 PixelOS `1795845872` B 槽（`boot_id` 由 `b69da8d1-87d2-4994-bc80-1e7a4d65cba4` 变为 `d42f066c-b695-48b0-bfb7-3af129b4abf3`，Windows 临时副本已清理）：
  - 回读 `build/B144/after.bin`（`397875` 字节，SHA-256 `0aa7d4ce819b0b99b70c1e085fbeabdf4df18a8a0d6ee57cc1f34aa89986ffc5`，`offset=385395`、`crc_ok=1/3`、`status=0`，存档于 `build/B144/report.txt`）：
  - **`DXE PASS stage=stock-gpt TD=OK MULTI16=OK ESP=NO PUB=NO`**
  - `SMR0=00000060 S2CR0=00020000 CR0=00290406`、`slot=0 cb=70 (0x46)`、`FSR=0x00000400`、`GFSR=0`、`PWR=0x33->0x11`、`CAP10 last=0x03a107ff blk=4096`、`PMBR=OK GPT1=OK ARR=OK GPT2=OK`、`GPT ent=32 esz=128 active=16 crc=0xd6208c1c`。
- **边界**：板级正式 `LapisUfsDxe` 驱动（`APRIORI` 调度、18 页 SMMU 映射、64 KiB 单 PRDT 多块 `READ(10)`、原厂盘优雅回退与 QHEE 安全卸载）已首次在 `HA2437CC` 实机一次通关；零磁盘写入、无刷写、未推送。下一步进入 B-145：构建与验证 TB520FU Stage 0 双系统启动路由（开机默认直进 Android、按住音量上进入 `UniXNU` 菜单从 `macos_esp` 引导 macOS 27.3）及独立双系统打包流水线。

### B-145 · TB520FU Stage 0 单分区双系统路由器实现与双路径实机验证通过（2026-12-29）

参照 `onepluspad-2pro-macos/boot/stage0/` 与 `tools/boot-hook.py`，结合 TB520FU 实机已核验的 SPMI v7 只读按键映射（`Tb520fuSpmiKeys.h`：`core=0x0C400000`、`cnfg=0x0C42D000`、`obsv=0x0C440000`，`PON 0x013` bit 7 电源 / bit 6 音量下，`PM8550 GPIO6 0x18D` bit 0 低有效音量上）及 PixelOS `boot.img`（Android v4 未压缩 ARM64 `Image`，`33.73 MiB`，`image_size=0x2260000`，`code1=0x146f687d` 指向 `0x1bda1f8`，分区容量 `96 MiB`），实现纯只读 Stage 0 预启动路由与可逆挂钩打包工具。

- **实现与离线验证**：
  1. `firmware/dualboot/{stage0_meta.h,stage0.c}` + `stage0_fdt.h`（去除本地字符串数组初始化，确保零 `.rodata`）：单翻译单元编译为纯 `.text` 无重定位扁平二进制 `stage0.bin`（`12,268` 字节，含 272 B `LAPIS-STAGE0-V1` 元数据与 8 KiB 栈），`tests/build_stage0.sh` 强制校验零 `R_AARCH64` 重定位、仅 `.text` 分配节、零 FP/SIMD 指令，并运行 ASan/UBSan 决策与 FDT 模式单测 `tests/test_stage0_host.c`。
  2. `scripts/lapis-stage0-hook.py` 与 `tests/test_dualboot_stage0.py`：在 Android 内核 `image_size` 后放置 `stage0.bin`（`0x2260000`），2 MiB 对齐放置 `BootShim + SILICIUM_UEFI.fd`（`0x2400000`），仅改写内核头 `code1`（分支至 `stage0`）与 `image_size`（`0x270a000`）。支持 `--seal avbtool.py`（96 MiB AVB SHA-256 封包，保留原厂 AVB 属性）、幂等重挂钩（两次输出逐字节一致）及 `--unhook-kernel`（逐字节还原原厂 PixelOS 内核 `883936b7…`）。全部 54 项 Python 双系统单测通过。
- **双路径实机无损验证（`build/B145`）**：基于真实 `build/PixelOS-1128/boot.img` + `stage0.bin` + B-144 `LapisUfsDxe` 固件在 `HA2437CC`（`lapis`、B 槽）连续执行两轮无损 `fastboot boot`（Windows 临时副本均已清理）：
  1. **路径 1 — 默认直通 Android**（`build/B145-final/B145-stage0-android.img`，`40,939,520` B，`force_uefi=0`，SHA-256 `fec516a4b96462ba8fd21dd056e12b57edb76d71a3a1c7dbc0333874ef597223`）：无按键下 Stage 0 在 EL1 关 MMU 态检查真实 `vendor_boot` FDT 与只读 SPMI v7 按键，直接跳转原 `code1`（`0x1bda1f8`），**14.3 秒直达 PixelOS B 桌面**（`boot_id` 变为 `95d7381a-3aaa-4794-a966-11aa1f76b9fd`，`uptime=12.91s`，零 UEFI 停留）。
  2. **路径 2 — Stage 0 跳转 UEFI + `LapisUfsDxe`**（`build/B145-final/B145-stage0-uefi.img`，`40,939,520` B，`force_uefi=1`，SHA-256 `3d36fb3c995308feb09b9f3ba9ee3a6e1e067fcec8e71d14496c248ec5039539`）：Stage 0 跳转 `uefi_offset=0x2400000` → `BootShim` 搬运 `SILICIUM_UEFI.fd` 至 `0xA7100000` → `LapisUfsDxe` 在 `APRIORI` 派发并自动返回 PixelOS B（`46.8s`，`boot_id` 变为 `fb85fd7e-190b-4178-8ca9-51aba3f391a6`）。回读 `build/B145/after_uefi.bin`（`202,696` B，SHA-256 `5beca26b09ee9b6ca20a535db0525c6f25a6f15ec55713a0dc1d329217579ace`，`offset=190216`、`crc_ok=0/3` 多数恢复通过，`status=0`）证实：**`DXE PASS stage=stock-gpt TD=OK MULTI16=OK ESP=NO PUB=NO`**、`SMR0=00000060 S2CR0=00020000 CR0=002d0406`、`slot=0 cb=70`、`FSR=0x400`、`GFSR=0`、`PWR=0x33->0x11`、`CAP10 last=03a107ff blk=4096`、`PMBR=OK GPT1=OK ARR=OK GPT2=OK`、`GPT ent=32 active=16 crc=0xd6208c1c`。
- **边界**：单分区 Stage 0 的 Android 零延迟直通与 UEFI/`LapisUfsDxe` 启动双路径均已实机无损通关，96 MiB AVB 封包与逐字节还原离线验证通过；零磁盘写入、无刷写、未推送。下一步进入 B-146：构建正式无诊断停顿的 RELEASE `TB520FU_ENABLE_UFS=1` 双系统 `boot.img` 与 `macos_esp` 打包验证流水线，全部就绪后等待用户确认是否执行实机分区与安装。

### B-146 · 正式 RELEASE 双系统 `boot.img` 构建流水线与实机无损验证通过（2026-12-29）

新增主机端一键构建脚本 `scripts/build-dualboot-boot.sh`（零设备访问、零写入），使用 `RELEASE_CLANGPDB`（无 `LapisReport`、无 8 秒诊断停顿、无 208 MiB 内嵌 ramdisk、标准 `LanaiPkg` SEC）编译正式 `TB520FU_ENABLE_UFS=1` 固件卷，并与 `stage0.bin` 及原厂/PixelOS Android v4 `boot.img` 打包为可安装双系统 `boot.img`。

- **构建与校验产物（`build/B146-dualboot`）**：
  - `RELEASE_CLANGPDB` `SILICIUM_UEFI.fd`（SHA-256 `b38f706cf8c4b42432a84590998b2ee206dc471e959aee904859ae66bfe55192`，`FVMAIN_COMPACT` 仅占 `17%` = `551,400 / 3,145,728` B）：脚本自动核验 `LapisUfsDxe` 位于 `APRIORI` 中 `Fat.inf` 之后、无 `LapisReport`、无闭源原厂 `UFSDxe`、链接标准 `PlatformSecLib`/`ArmSmmuGr0Write`/`ArmSmmuCbWrite`。
  - `stage0.bin`（`12,268` B，SHA-256 `a1cc727c84238cb199152fafb48043ff8030299c11117bc3b0765e53b934a13d`）与 UEFI-only `uefi-only.img`（`1,650,688` B，SHA-256 `008106203eec735a0df0fab5a88e43c90cad04bb1e0ec41ff2e3ac345fcf413f`，`BootShim+FD` 原始跨度 `0x300130`）。
  - **`boot-dualboot-unsealed.img`**（`40,902,656` B，SHA-256 `6436ee44de2cf330fa8043568a56163533837109bf47bd91800f9454ed681a21`，用于无损 `fastboot boot`）与 **`boot-dualboot-sealed.img`**（`100,663,296` B = 96 MiB 精确 AVB SHA-256 封包，SHA-256 `e0977505a8a6a669cad6a099733f1d355016ce9e30306c6b073010ea8d5c23cd`，幂等重挂钩一致且 `--unhook-kernel` 逐字节还原 PixelOS 内核 `883936b7…`）。54 项 Python 单测全通过。
- **实机无损验证**：`boot-dualboot-unsealed.img` 在 `HA2437CC`（`lapis`、B 槽）无损 `fastboot boot` 通过，**14.3 秒直通返回 PixelOS B**（`boot_id` 变为 `7c966d20-416e-4c98-8576-873537eca0cb`，`uptime=12.86s`，Windows 临时副本已清理）。
- **待用户授权边界**：全部无需写盘的双系统软件栈（GPT 规划器 + `LapisUfsDxe` 64 KiB 多块只读驱动 + Stage 0 路由器 + 正式 RELEASE 96 MiB AVB 封包 `boot-dualboot-sealed.img`）均已开发并实机无损验证就绪。下一步涉及**破坏性实机操作**（调整 LUN 0 `userdata` 创建 `macos_esp`/`macos`/`macos_data`、写入载荷并刷入 `boot_b`），须待用户明确确认分区配比并授权后再执行。

### B-147 · 实机双系统正式分区安装与双系统全链路实测通过（2026-12-29）

在用户明确授权（“正式执行实机双系统分区与安装”）后，在 `HA2437CC`（`lapis`、`current-slot: b`、`unlocked: yes`、`snapshot-update-status: none`）完成全量备份、真实 19 分区 LUN 0 GPT 写入、macOS 27.3 与 PixelOS Android 双系统正式安装与双路径实机验收，并针对实机硬件特性合入两项兼容修补。

- **实机兼容性修补**：
  1. `firmware/dualboot/lapis_esp.h`：实机 `HA2437CC` 原厂 PMBR 分区项 `SizeInLBA`（偏移 458）为高通/UEFI 规范允许的 `0xFFFFFFFF`（而非 `LAST`）；同步放行 `LAST` 与 `0xFFFFFFFF`（与 `LapisUfsDxe.c` 保持一致）。
  2. `firmware/dualboot/stage0_meta.h` 与 `tests/test_stage0_host.c`：实机确认联想 ABL 在早期黑屏阶段会截获持续按住的音量+（进 `fastboot`）和音量-（进 `recovery`）；Stage 0 扩展为在解锁警告 / Lenovo Logo 出现后单按 **音量+** 或 **音量-** 均可进入 UEFI 双系统菜单（双键同按或无按键保持默认直进 Android），主机 ASan/UBSan 单测与 54 项 Python 单测全通过。
- **原厂分区表与启动分区完整备份（`build/B147-backup/`）**：
  - `sda_primary_lba0_5.bin`（`24,576` B，SHA-256 `6753c6667842b89b94535bcdd76ca17d0b0a73f8ac03f3b4c36ae32a678cba01`）
  - `sda_backup_lba60884987_60884991.bin`（`20,480` B，SHA-256 `5b5f0cd6afc6309e7e30fcb7605f8a20815d98f65572468728252cf9487359d4`）
  - `boot_b_live.img`（`100,663,296` B，SHA-256 `5314cf0d4c6f20296763c5a2b84bc429bfce659f40c637736c83a38ebc78d554`，与 `build/PixelOS-1128/boot.img` 逐字节一致）
- **真实 19 分区 GPT 与载荷刷入（`build/B147-install/` & `build/B147-boot/`）**：
  - 方案 A（48 GiB Android / 1 GiB ESP / 24 GiB macOS / 136.469 GiB macOS Data [128 GiB APFS 种子]）：100% 逐字节保留实机原厂 PMBR、真实 `disk_guid`（`c44de25d-c71f-cafa-a629-118a707f9da0`）、前 15 个原厂分区项（`proinfo..pstoredump`）及 `userdata` 原类型/唯一 GUID 与标志位。主/备 GPT（`753c0e6b…` / `4b7192e0…`）通过 `gpt.py`、生产 `ShengUfs` C++ 解析器（`check_dualboot_layout.sh`）与 `lapis_esp.h` 校验，写入 `/dev/block/sda` 并回读逐字节核对 SHA-256 100% 一致。
  - `fastboot` 实查四项新分区尺寸准确：`userdata=0xC00000000`（48 GiB）、`macos_esp=0x40000000`（1 GiB，LBA `18556928..18819071`）、`macos=0x600000000`（24 GiB，LBA `18819072..25110527`）、`macos_data=0x221DFFB000`（136.469 GiB，LBA `25110528..60884986`，`overlay_lba=27067386`，`bitmap_blocks=1024`）。
  - 擦除 `metadata` 与缩容后 `userdata`，依次刷入 `macos_esp`（`189,458` KiB sparse FAT32，含 `TB520FU Dualboot` `unixnu.toml` + B-109 `main` `kernel.macho*` + `scratch-data.img` + `tb520fu-root-partition=macos tb520fu-data-partition=macos_data`）、`macos_data`（4 KiB sparse `SHNGDATA` 头 + 空白位图）、`macos`（`16.39` GiB `22/22` sparse `SHNGROOT` v2 `35b1c581…`），以及正式 **RELEASE** 双系统 `boot_b`（`build/B147-boot/boot-dualboot-sealed.img`，`100,663,296` B = 96 MiB AVB SHA-256 封包，SHA-256 `c85d8a929c78553fb8576d2a1799d328e30200465ce16ddaa23466838d350a24`，`stage0.bin` `12,272` B `1deefe19…`，`RELEASE_CLANGPDB` FD `b38f706c…`）。Windows 临时副本全部清理。
- **双系统真机验收通过**：
  - **macOS 27.3 路径**：解锁警告 / Lenovo Logo 出现后按住 **音量+** 或 **音量-** → Stage 0 跳转 `BootShim` + 正式 RELEASE `LapisUfsDxe` 挂载真实 UFS 4.0 `macos_esp` → 显示 `2944×1840` `TB520FU DUALBOOT` 图形菜单（存档于 `build/B147-install/menu_screen.jpg`）→ 选 `2 macOS 27.3` 后经 64 KiB 多块只读加载、`ExitBootServices` 干净停机与 XNU `ShengUfs` 双分区（`macos`/`macos_data`）交接，**直接进入 macOS 27.3 登录界面**（正式 RELEASE 版无 `DEBUG` 屏显白字）。
  - **PixelOS Android 路径**：不按任何键正常启动，Stage 0 零延迟直通原 PixelOS 内核，**正常进入 PixelOS Android 系统**（新 48 GiB `userdata`）。用户确认两个系统均已进入且满意当前按键与引导体验。本地提交，未推送。

### B-148 · 开机默认图形选择菜单（PMK8550 SDAM2 一次性标记）与 Recovery / Fastboot / EDL (9008) 全部实机验收通过（2026-12-29）

根据用户要求，将双系统体验升级为**开机默认自动进入 `2944×1840` `TB520FU DUALBOOT` 图形菜单**（无需卡时机按音量键），并在菜单新增 **Reboot to Recovery**、**Reboot to Fastboot** 与带二次确认的 **Reboot to EDL (9008)** 三个运维入口（共 6 项：`Android`、`macOS 27.3`、`Reboot to Recovery`、`Reboot to Fastboot`、`Reboot to EDL (9008)`、`Shut Down`）。

- **PMK8550 SDAM2 跨重启一次性标记与防循环机制**：
  - 参照 `onepluspad-2pro-macos` 并核对 `live.dts`（`pmk8550@0/sdam@7100`，PPID `0x071`，EE 0 写归属，`SPMI_CHNL=0x0C500000`），选用原厂未占用的 2 字节空闲槽位 `0x50..0x51`，以反码配对 `[0x01, 0xFE]` 表示一次性直进 Android/Recovery（写时先写反码再写值，清零时先清值再清反码，每次均回读校验）。
  - `stage0_meta.h` / `stage0.c` / `lapis-stage0-hook.py` 默认启用 `LAPIS_STAGE0_FLAG_DEFAULT_MENU`（保留 `--key-trigger` 兼容旧模式）：正常开机默认进入 UEFI 菜单；读到 `[0x01, 0xFE]` 时立即清零并直通 Android 内核；若 SDAM2 不可达则安全回退按键触发，绝不死循环。
  - `stage0_fdt.h` 新增零 `.rodata` 的 Android 14 `initrd` 尾部 `#BOOTCONFIG\n` 校验解析（校验魔数与累加和），识别 `androidboot.mode=recovery/charger/charging` 自动直通 Android（实机 ADB `getprop` 证实 TB520FU 正常启动默认带 `ro.boot.force_normal_boot=0`，故不将其作为 Recovery 判据）。
- **Recovery / Fastboot / EDL (9008) 实机硬件机制（`LapisReboot.efi` + `LapisUfsDxe` `LapisResetNotify`）**：
  - 新增 `tb520fuPkg/Applications/LapisReboot/`（仅 `2,560` B 纯 ARM64 EFI 应用），由 `unixnu.toml` `type = "efi"` 调用，向 `gRT->ResetSystem(EfiResetPlatformSpecific, ...)` 传递 `recovery` / `fastboot` / `edl` 标签；所有硬件操作统一收敛于 `LapisUfsDxe.c` 的 `LapisResetNotify`（且在任意重启/关机前干净停 UFS）。
  - **`Android`**（`action = "reset"`）：写入 SDAM2 `0x50..0x51 = [0x01, 0xFE]` → 重启后 Stage 0 消费并直进 Android。
  - **`Reboot to Recovery`**：经反汇编 `abl.elf` 证实 `SDAM2 0x48` bits `<1 7> = 0x01` 置位 `BootIntoRecovery=1` 后，Android 14 A/B GKI 仍通过 `boot_b` 启动 Recovery（`Booting into Recovery Mode via Boot`）；因此同时写入 SDAM2 `0x48 = 0x01` 与一次性直通标记 `0x50..0x51 = [0x01, 0xFE]`，直接进入 PixelOS Recovery。
  - **`Reboot to Fastboot`**：清零 `0x50..0x51` 并写入 `SDAM2 0x48` bits `<1 7> = 0x02`（`mode-bootloader`），重启直进 ABL `fastboot`。
  - **`Reboot to EDL (9008)`**：菜单配置 `confirm` 二次确认防误触；经核对本机 `uefi_b.img` `uefiplat.cfg`（`DloadCookieAddr = 0x01FD9000`、`DloadCookieValue = 0x10`）与 `live.dts`（`qcom,dload-mode = <0x03 0x19000>`），先通过 `QCOM_SCM_IO_READ/WRITE`（`0xC2000501/0xC2000502`，回退 32 位）清除 CrashDump 位 `0x30` 并置位 EDL bit 0（`0x01`），再调用 `PSCI SYSTEM_RESET2(0xC4000012, 0x80000000, 1)`，避免进入 CrashDump/骁龙救援模式而直进真正 **9008 EDL**。
- **离线验证与实机全项验收（`build/B148-v3` & `build/B148-full`）**：
  - 54 项 Python 单测、Stage 0 ASan/UBSan（含 bootconfig 魔数/校验和与默认菜单测试）、SM8650 UFS ASan/UBSan 及官方 ZUXOS `1.5.10.186` `boot.img` 离线挂钩（`4ae74fd7…`）全通过。
  - 实机 `HA2437CC` 刷入更新后的 `boot_b`（`build/B148-v3/boot-dualboot-sealed.img`，SHA-256 `f140209873ca750bc890f072d7d481a4b873abb1a22427e432762f5bfeea7dd7`）与 `macos_esp`（`build/B148-full/macos_esp.simg`，SHA-256 `079d8ac2980d03fe3a6adca7e14c518265fd6145b58c4be1cb1d0d009c7ff217`，含 `LapisReboot.efi` `0200aae7…`），Windows 临时副本已清理。
  - **用户实机逐项验收全通过**：开机自动进图形菜单、`Android` 一次性直进不循环、`macOS 27.3` 干净登录、`Reboot to Fastboot`、`Reboot to Recovery`、`Reboot to EDL (9008)`（二次确认后直进 9008）全部正常。
