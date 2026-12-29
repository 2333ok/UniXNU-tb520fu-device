// SPDX-License-Identifier: BSD-2-Clause-Patent
.section .text.boot,"ax"
.global _start
_start:
    ldr x0, =0x41000000
    mov sp, x0
    adr x0, Table
    mrs x1, CurrentEL
    cmp x1, #4
    b.ne 1f
    msr vbar_el1, x0
    mrs x2, sctlr_el1
    orr x2, x2, #2
    msr sctlr_el1, x2
    b 2f
1:  msr vbar_el2, x0
    mrs x2, sctlr_el2
    orr x2, x2, #2
    msr sctlr_el2, x2
2:  isb
    bl run
LapisDefault:
    wfi
    b LapisDefault
.ltorg
.balign 2048
Table:
    .rept 4
    b LapisDefault
    .balign 128
    .endr
    b LapisSync
    .balign 128
    .rept 11
    b LapisDefault
    .balign 128
    .endr
#include "presec_load.inc"
