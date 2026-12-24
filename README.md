# UniXNU-tb520fu

Clean Format 2 UniXNU device repository for **Lenovo Yoga Tab Plus / YOGA Pad Pro (TB520FU, `lapis`)**.

## Hardware Baseline (Verified from Live `ZUI_18.5.10.037_ST_260929`)

- SoC: Qualcomm SM8650 (`pineapple`, 8-core: `2×A520 + 3×A720 + 2×A720 + 1×X4`)
- GPU / Video: Adreno 750 (`gen70900`, ZAP `0x9b09a000`), Iris33 (`vpu33_4v.mbn`)
- Display: `2944x1840` Tianma NT36532 (dual 4-lane DSI + DSC 1.1 video mode, 30/60/90/120/144 Hz)
- Backlight: Dual KTZ8866 (`0x11` on `QUP1_SE6` `0xa98000` & `QUP1_SE7` `0xa9c000`, `hwen=GPIO82`, `enp=GPIO72`, `enn=GPIO73`)
- Audio: 6× AW882xx smart PAs (`0xa98000`: `0x34/0x35/0x36` rst `GPIO128`; `0xa9c000`: `0x34/0x35/0x36` rst `GPIO28`) + WCD939x
- Touch / Pen: Novatek NT36532 SPI (`a90000.spi`)
- Pogo Keyboard / Touchpad: 3-pin UART (`QUP2_SE2` `0x888000`, `/dev/ttyHS1`)
- Wireless: WCN7850 (`kiwi_v2`)
- Battery: `10,200 mAh` (PMIC GLINK `battmgr`)

## Usage

Run from the sibling `UniXNU` checkout (`../dev`):

```bash
export UNIXNU_TOOLCHAIN=/opt/unixnu-linux
export UNIXNU_OUT="$HOME/UniXNU-TB520FU/build/tb520fu-dev"
./unixnu defconfig tb520fu_macos_defconfig -D ../tb520fu \
  --os macos-27.3-26C5035r --config "$HOME/UniXNU-TB520FU/inputs/tb520fu/unixnu.local.toml"
./unixnu status --json --os macos-27.3-26C5035r \
  --config "$HOME/UniXNU-TB520FU/inputs/tb520fu/unixnu.local.toml"
```

## Branch Policy

- Develop exclusively on `dev`.
- Merge to `main` only after a feature is verified and explicitly approved.
