# UniXNU-TB520FU 适配进度

**Lenovo Yoga Tab Plus / YOGA Pad Pro（TB520FU，代号 `lapis`，SM8650）** 的干净 Format 2 UniXNU 设备仓库（目标系统：`macos-27.3-26C5035r`）。

- **当前阶段**：4.2 显示与背光。已在真机验证双 KTZ8866 亮度调节、SM8650 DPU 直扫与硬件 VSync。
- **当前分支**：`dev`（唯一开发分支；功能实机验证定稿并确认后才合入 `main`）
- **最近更新**：2026-12-26

---

## 适配进度总览

状态说明：`[x]` 已完成并验证 · `[~]` 进行中 · `[ ]` 未开始 · `[!]` 待排查/阻塞

| 阶段 | 模块 / 功能 | 状态 | 当前说明 |
| :---: | --- | :---: | --- |
| 0 | Linux Mach-O 工具链 | `[x]` | `/opt/unixnu-linux` 已完成 `arm64e` 编译、重定位链接与 LZFSE 验收 |
| 0 | Format 2 设备仓库骨架 | `[x]` | 已建立 `board.toml`、`soc/soc.toml`、`feeds.toml`、`configs/`，并通过 `./unixnu status --json` |
| 0 | 上游依赖与子模块拉取 | `[x]` | `./unixnu fetch` 通过，已锁定 `unixnu.lock` |
| 0 | 实机硬件与固件提取 | `[x]` | 从 `HA2437CC`（`ZUI_18.5.10.037_ST_260929`）提取实时 `live.dtb`/`live.dts`、GPT 分区几何、未修补 `uefi_b`/`dtbo_b`/`vendor_boot_b`/`xbl_b`；固件 SHA-256 校验 **271/274** 通过（缺 3 个可选 QNN/相机 DSP 库） |
| 0 | IPSW 与 Apple SDK | `[x]` | `UniversalMac_27.3_26C5035r_Restore.ipsw` 提取 `kernelcache.decompressed` SHA-256 100% 匹配；`Xcode_26.6` 已提取 `MacOSX.sdk` 与 `iPhoneOS.sdk` |
| 1 | 最小 XNU 内核编译与预链接 | `[x]` | 主机验证通过：`kernel.macho`（136M `arm64e MH_FILESET`，SHA-256 `ac23995e...`） |
| 1 | UEFI 引导（`tb520fuPkg`） | `[x]` | 主机验证通过：唯一干净 `tb520fuPkg`（`uefi-sheng@66421cb7`），`SILICIUM_UEFI.fd` 精确 `0x300000` B（SHA-256 `80fead9c...`），48 内存区间 0 重叠 |
| 1 | `payload.img` & `boot.img`（v4 `uefi-chunks`） | `[x]` | 主机验证通过（不含 Data seed）：`boot.img` `41,811,968 B`（~39.9 MiB，SHA-256 `670dd953...`），内嵌 `SILICIUM_UEFI.fd` + `live.dtb` + `kernel.macho` + `StaticTrustCache`，待实机 `fastboot boot` 首启测试 |
| 1 | UFS / APFS 根挂载与进入桌面（GOP） | `[x]` | 保留 GOP 作为启动及直扫不适用时的显示路径。 |
| 2 | GPU 加速（Adreno 750 + NativeMetal V2） | `[ ]` | 直接使用上游 `Adreno740` + `NativeMetal`（不复用旧仓库 32 个魔改补丁） |
| 4.2 | 背光亮度（双 KTZ8866） | `[x]` | macOS 原生滑块实测通过。SE6 和 SE7 共用锁，仅修改两颗 `0x11` 的亮度寄存器，保留固件供电与偏压配置。 |
| 4.2 | DPU 直扫与硬件 VSync | `[x]` | 原生 2944×1840 单层 BGRA，VIG0/1 共用帧地址。默认面板 120 Hz，系统按 60 Hz 接收 VSync。天马面板可在启动时选择 120 或 144 Hz。 |
| 3 | 触控与实体键（NT36532 / SPMI） | `[ ]` | 适配天马/BOE 固件与 `1840×2944` 右旋映射 |
| 3 | 磁吸键盘与触控板（Pogo UART） | `[ ]` | `QUP2_SE2` (`0x888000`)；待核对 `GPIO 119` 与 `haptic_hv_l@5B` 的复用情况 |
| 3 | 音量与音频（6× AW882xx + HAL） | `[ ]` | 双总线 6 功放 + 持久化 CoreAudio HAL（保护 `GPIO 72/73` 面板偏置） |
| 3 | 电量显示与 SMC | `[ ]` | `10,200 mAh` PMIC GLINK `battmgr`，需过滤 `wls_tx`/`ucsi-source-psy-*` |
| 4 | CPUFreq / 功耗模式（8 核 `2+3+2+1`） | `[ ]` | 已接入四域 EPSS 和共享 L3 动态调频、19 路 CPU 温控，尚无用户可选功耗模式 |
| 4 | 视频硬解（Iris33） | `[ ]` | 待接入 `vpu33_4v.mbn` |
| 4 | USB-C / OTG / DP | `[ ]` | 单 DWC3 `0x0A600000` + PS5169 mux + WCD939x USBSS mux |
| 4 | Wi-Fi 7 & 蓝牙（WCN7850） | `[ ]` | 原生 Wi-Fi 菜单、WPA2 和唤醒重连已验证，Wi-Fi 7 特性和蓝牙待验收 |
| 5 | 传感器 / 自动旋转 / 相机 | `[ ]` | 以 `*lapis*.json` 实机配置为准 |
| 5 | 睡眠唤醒与待机功耗 | `[ ]` | 已验证系统浅睡眠与电源键唤醒，睡眠计时已修复，浅睡时请求 CPU 和 L3 最低档，待测量待机功耗 |
| 6 | 全源码可复现验收与合入 `main` | `[ ]` | 需实机验证通过并经确认后合入 |

---

## 实机核实的硬件基线（`ZUI_18.5.10.037_ST_260929`）

以下参数直接提取自实机 `qcom,lapis-qrd`（`HA2437CC`，slot `_b`）与实时设备树：

- **SoC / CPU**：Qualcomm SM8650（`pineapple`），8 核 `2+3+2+1`
  - `cpu0-1`：`0xd80`（A520，最高 2.2656 GHz）
  - `cpu2-4`：`0xd81`（A720，最高 3.1488 GHz）
  - `cpu5-6`：`0xd81`（A720，最高 2.9568 GHz）
  - `cpu7`：`0xd82`（X4，最高 3.3024 GHz）
- **GPU / 视频**：Adreno 750（`gen70900`，`gpu_microcode_region@9b09a000` 8 KiB），Iris33（`vpu33_4v.mbn`）
- **显示面板**：`2944×1840` Tianma NT36532（双 4-lane DSI + DSC 1.1 video mode，30/60/90/120/144 Hz；`splash_region@d5100000` 43 MiB）
- **背光**：双 KTZ8866（`QUP1_SE6` `0xa98000` / `QUP1_SE7` `0xa9c000` `0x11`，`hwen=GPIO82`，`enp=GPIO72`，`enn=GPIO73`，`max=2047`）
- **音频**：6× `aw882xx_smartpa`
  - `0xa98000`：`0x34` (ch0)、`0x36` (ch2)、`0x35` (ch4)，复位 `GPIO128`
  - `0xa9c000`：`0x34` (ch1)、`0x35` (ch3)、`0x36` (ch5)，复位 `GPIO28`
- **振动马达**：`haptic_hv_r@5A`、`haptic_hv_l@5B`（挂于 `0xa9c000`）
- **触控 / 手写笔**：Novatek NT36532 SPI（`a90000.spi`）
- **磁吸键盘 / 触控板**：3-pin Pogo UART `QUP2_SE2`（`0x888000`，`/dev/ttyHS1`），DT 引用 GPIO `10/11/173/198/171/119/180/200`
- **电池**：`10,200 mAh`（PMIC GLINK `battmgr`）
- **存储分区**：`userdata` (`sda16`) 在 4 KiB 逻辑扇区下 `first_lba=5972392`、`last_lba=60884986`

---

## 已知待跟进问题

- `live.dts` 中 `haptic_hv_l@5B`（`reset-gpio = 0x77`）与 `lenovo_kb`（`tx-en-gpios = 0x77`）均引用了 **GPIO 119** 且均处于启用状态，阶段 3 适配 Pogo 时需实机核实复用/互斥关系。
- Linux 主机上 `./unixnu` 的 `--skip-setup` 与 `seed-data-grow` 依赖 macOS `hdiutil`，阶段 1 打包 Data seed 前需确定替代方案。
- 阶段 0 未提取原厂 `boot_b`（实机当前 `boot_b` 已由 KSU 修补）与 3 个可选 QNN/相机 DSP 库（不影响当前移植目标）。

---

## 基本用法

在同级 `UniXNU` 工作树（`../dev`）下执行：

```bash
export UNIXNU_TOOLCHAIN=/opt/unixnu-linux
export UNIXNU_OUT="$HOME/UniXNU-TB520FU/build/tb520fu-dev"
./unixnu defconfig tb520fu_macos_defconfig -D ../tb520fu \
  --os macos-27.3-26C5035r --config "$HOME/UniXNU-TB520FU/inputs/tb520fu/unixnu.local.toml"
./unixnu status --json --os macos-27.3-26C5035r \
  --config "$HOME/UniXNU-TB520FU/inputs/tb520fu/unixnu.local.toml"
```

## 仓库与参考原则

- **分支策略**：所有开发、修复和验证均在 `dev` 进行；仅在功能明确实现、实机验证通过且确认无需再更改后合入 `main`。
- **代码来源优先级**：优先使用上游 `UniXNU` 与 `NativeMetal`，其次参考 `UniXNU-tb710fu`、`SteamOS-ARM-Port-TB520FU`、`android_device_lenovo_TB520FU`、`proprietary_vendor_lenovo_TB520FU` 及 `onepluspad-2pro-macos`；已弃用旧仓库仅作最低优先级只读兜底参考。
- **目录整洁**：构建输出、日志与临时文件统一放入工作区 `build/`，外部输入统一放入 `inputs/`，严禁污染 Git 仓库。

## 天马 NT36532 刷新率

在 `board.toml` 的内核参数中只保留一个 `vsync=` 项。默认 `vsync=60` 使用固件的 120 Hz 扫描，每两帧通知一次。设为 `vsync=120` 可接收每帧通知。实验选项 `vsync=144` 在启动时切换双 DSI 时序，核对两路 INTF 帧计数后再发布刷新率。若切换验证失败，驱动会尝试恢复 120 Hz。未提供运行中切换。

144 Hz 可能停用主动笔扫描。使用主动笔时建议选择 120 Hz 或保留默认设置。开发版串口 `disp` 可核对 `period_us`（约 6944 或 8333）、`vobs`、`irq`、`sent` 和错误计数。面板扫描频率与应用绘制帧率分开统计。
