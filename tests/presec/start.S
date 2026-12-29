// SPDX-License-Identifier: BSD-2-Clause-Patent
// QEMU virt only, RAM starts at 0x40000000.
.section .text.boot,"ax"
.global _start
_start:
    ldr x0, =0x41000000
    mov sp, x0
    bl run
1:  wfi
    b 1b
