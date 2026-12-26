/* SPDX-License-Identifier: BSD-2-Clause-Patent */
// Adapted from UniXNU-tb710fu@4c507c1 package/Tb710fuBluetooth/Tb710fuBluetoothBoard.h
/* TB520FU / lapis SM8650. Local evidence: /aliases/hsuart0,
 * /soc/bt_kiwi and qupv3_se14_4uart_pins in live.dtb (tests/check_bt_dtb.py).
 * SoC register encodings and sm8650.dtsi line references below come from the
 * TB710FU port. The Wi-Fi driver owns GPIO16 and the WCN7850 rail votes.
 */
#ifndef TB520FU_BLUETOOTH_BOARD_H
#define TB520FU_BLUETOOTH_BOARD_H

/* ---- GENI UART serial engine ----------------------------------------------------------------
 * sm8650.dtsi:2489-2500  uart14: serial@898000, compatible "qcom,geni-uart", reg <0 0x00898000 0 0x4000>,
 * interrupts <GIC_SPI 461 IRQ_TYPE_LEVEL_HIGH 0>, clocks <&gcc GCC_QUPV3_WRAP2_S6_CLK> ("se").
 * This is QUP wrapper 2, serial engine 6. The board selects it as serial1 (dts:30) and attaches the
 * Bluetooth node to it (dts:1223-1239). It is not the debug console: uart15 (0x0089c000, SE7) is. */
#define TB_BT_SE_PHYS 0x00898000u
#define TB_BT_SE_BYTES 0x4000u
#define TB_BT_SPI 461u                       /* GIC_SPI 461 -> INTID 32 + 461 = 493 */
#define TB_BT_INTID (32u + TB_BT_SPI)

/* QUP wrapper 2 core ("qupv3_id_1: geniqup@8c0000", sm8650.dtsi:2026-2028). The wrapper's own 0x2000-byte
 * block holds QUPV3_HW_VER and the common config registers; SEs 0..7 sit at 0x880000 + n * 0x4000, so SE6
 * (uart14) at 0x898000 is inside this wrapper even though its address is below the core's. */
#define TB_BT_WRAPPER_PHYS 0x008c0000u
#define TB_BT_WRAPPER_BYTES 0x2000u

/* ---- GCC (clock controller) ------------------------------------------------------------------
 * sm8650.dtsi:1967-1969  gcc: clock-controller@100000, reg <0 0x00100000 0 0x1f4200>.
 * The SM8650 GCC clock driver (linux-gcc-sm8650.c in .work/usb-cdc-hardware-reference) describes the
 * UART14 source exactly:
 *   gcc_qupv3_wrap2_s6_clk_src  cmd_rcgr = 0x1e760, mnd_width 16, hid_width 5, parent_map_10,
 *                               ftbl_gcc_qupv3_wrap2_s6_clk_src            (lines 1191-1198)
 *   gcc_qupv3_wrap2_s6_clk      halt_reg 0x1e754, enable_reg 0x52010, enable_mask BIT(10)  (2788-2793)
 *   gcc_qupv3_wrap2_core_clk    halt_reg 0x23294, enable_reg 0x52010, enable_mask BIT(0)   (2627-2632)
 * parent_map_10 (lines 389-394) puts GCC_GPLL0_OUT_EVEN at index 6; every ftbl entry for this root is
 * GPLL0_EVEN at pre-div 1 with a 16-bit M/N, e.g. F(7372800, GPLL0_EVEN, 1, 384, 15625) (1167-1180). */
#define TB_BT_GCC_PHYS 0x00100000u
#define TB_BT_GCC_BYTES 0x1f4200u
#define TB_BT_GCC_RCG_OFF 0x1e760u           /* gcc_qupv3_wrap2_s6_clk_src.cmd_rcgr */
#define TB_BT_GCC_BRANCH_OFF 0x52010u        /* every wrap2 branch vote lives in this register */
#define TB_BT_GCC_S6_BRANCH_BIT 10u          /* gcc_qupv3_wrap2_s6_clk.enable_mask */
#define TB_BT_GCC_CORE_BRANCH_BIT 0u         /* gcc_qupv3_wrap2_core_clk.enable_mask */
/* Three more wrap2 branches share 0x52010 and were never voted. The comparable SM8550 port
 * (UniXNU-caihong PadBluetooth.cpp) votes all five - 0x40f - and waits for five halt registers
 * before touching the SE. Driving only S6 + core leaves the wrapper's AHB and 2x domains
 * unclocked, which matches the observed failure: the controller transmits (M_TX_FIFO_WATERMARK
 * set) while the receive side stays in S_GENI_CMD_ACTIVE and the module answers nothing.
 *
 * gcc-sm8650.c is authoritative; each is BRANCH_HALT_VOTED:
 *   BIT(1) gcc_qupv3_wrap_2_s_ahb_clk    halt 0x23290
 *   BIT(2) gcc_qupv3_wrap_2_m_ahb_clk    halt 0x2328c
 *   BIT(3) gcc_qupv3_wrap2_core_2x_clk   halt 0x232a4
 *   BIT(10) gcc_qupv3_wrap2_s6_clk       halt 0x1e754
 *   BIT(0) gcc_qupv3_wrap2_core_clk      halt 0x23294
 *
 * The bit/halt definitions live in Tb520fuBluetoothClock.h (TB_BT_BRANCH_*); they are not
 * duplicated here so the two cannot drift apart. */
#define TB_BT_GCC_S6_HALT_OFF 0x1e754u       /* BRANCH_HALT_VOTED: bit 31 is the vote */
#define TB_BT_GCC_CORE_HALT_OFF 0x23294u
#define TB_BT_GCC_HALT_VOTED_BIT 31u

/* ---- TLMM (pin controller) -------------------------------------------------------------------
 * sm8650.dtsi:6113-6125  tlmm: pinctrl@f100000, reg <0 0x0f100000 0 0x300000>, gpio-ranges 211 pins,
 * interrupts <GIC_SPI 208 IRQ_TYPE_LEVEL_HIGH 0>. Register layout (.ctl at pin + 0x0, .io at + 0x4,
 * 0x1000 per pin, mux_bit 2, drv_bit 6, pull_bit 0, oe_bit 9, in_bit 0, out_bit 1) is pinctrl-sm8650.c
 * PINGROUP() (lines 30-58) and is mirrored in Tb520fuBluetoothPower.h. */
#define TB_BT_TLMM_PHYS 0x0f100000u
#define TB_BT_TLMM_BYTES 0x300000u

/* bt_kiwi: bt-reset-gpio, bt-sw-ctrl-gpio and wl-reset-gpio. */
#define TB_BT_BT_EN_GPIO 17u
#define TB_BT_SW_CTRL_GPIO 18u
#define TB_BT_WLAN_EN_GPIO 16u
#define TB_BT_BT_EN_DRIVE 7u                 /* 16 mA: (7 + 1) * 2 */
#define TB_BT_BT_EN_BIAS 0u                   /* bias-disable */
#define TB_BT_SW_CTRL_DRIVE 0u               /* Linux default, 2 mA */
#define TB_BT_SW_CTRL_BIAS 1u                /* bias-pull-down */
#define TB_BT_GPIO_FUNC 0u                   /* function "gpio" is index 0 of every pingroup */

/* live.dtb active pinctrl: CTS unbiased, RTS down, TX up, RX unbiased. */
#define TB_BT_PIN_TX 26u
#define TB_BT_PIN_RX 27u
#define TB_BT_PIN_CTS 24u
#define TB_BT_PIN_RTS 25u
#define TB_BT_UART_FUNC 1u                   /* qup2_se6 in each pin's own function list */
#define TB_BT_UART_DRIVE 0u                  /* drive-strength 2 mA: (0 + 1) * 2 */
#define TB_BT_UART_CTS_RTS_BIAS 1u           /* bias-pull-down */

/* ---- Bluetooth node ---------------------------------------------------------------------------
 * dts:1223-1239  &uart14 { status "okay"; bluetooth { compatible "qcom,wcn7850-bt";
 *                vddrfacmn/vddaon/vddwlcx/vddwlmx/vddrfa0p8/vddrfa1p2/vddrfa1p8 <- vreg_pmu_*;
 *                max-speed = <3200000>; }; };
 * No enable-gpios and no swctrl-gpios: both lines belong to the PMU node above. max-speed is the
 * operating speed this driver switches to after the QCA ROM version read. */
#define TB_BT_COMPATIBLE "qcom,wcn7850-bt"
#define TB_BT_MAX_SPEED 3200000u
#define TB_BT_INIT_SPEED 115200u

/* Firmware from the owner-supplied BTFM image, validated in the build. */
#define TB_BT_FW_PATCH_NAME "hmtbtfw20.tlv"
#define TB_BT_FW_NVM_NAME "hmtnv20_Lapis.bin"
#endif
