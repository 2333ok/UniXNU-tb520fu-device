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
