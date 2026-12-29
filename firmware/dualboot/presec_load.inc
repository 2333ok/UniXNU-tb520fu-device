// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in the SEC vector translation unit. Recover only a synchronous
// same-EL data read abort at the one probe load. No retry and no MMIO store.
.text
.p2align 2
.global LapisLoad
LapisLoad:
    dsb sy
LapisReadPC:
    ldr w9, [x0]
    dsb sy
    str w9, [x1]
    mov w0, #1
    ret
LapisDenied:
    mov w0, wzr
    ret
LapisSync:
    mrs x9, CurrentEL
    cmp x9, #4
    b.eq 1f
    cmp x9, #8
    b.ne LapisDefault
    mrs x10, elr_el2
    mrs x11, esr_el2
    b 2f
1:  mrs x10, elr_el1
    mrs x11, esr_el1
2:  adr x12, LapisReadPC
    cmp x10, x12
    b.ne LapisDefault
    ubfx x10, x11, #26, #6
    cmp x10, #0x25
    b.ne LapisDefault
    tbnz x11, #6, LapisDefault
    adr x10, LapisDenied
    cmp x9, #4
    b.eq 3f
    msr elr_el2, x10
    eret
3:  msr elr_el1, x10
    eret
