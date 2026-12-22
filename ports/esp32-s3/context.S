/* Xtensa LX7 (ESP32-S3) Windowed ABI exception vectors and context switcher.
 *
 * Saved thread frame layout (144 bytes, 16-byte aligned on thread stack):
 *   +0x00: PC (EPC1)       +0x18: EXCCAUSE       +0x20..+0x5C: a0..a15
 *   +0x04: PS              +0x1C: reserved       +0x60..+0x8F: base-save pad
 *   +0x08: SAR
 *   +0x0C: LBEG
 *   +0x10: LEND
 *   +0x14: LCOUNT
 */
.section .vectors,"ax",@progbits
.align 1024
.global _xt_vectors
_xt_vectors:

/* +0x000: WindowOverflow4 */
    .org _xt_vectors + 0x000
    s32e    a0, a5, -16
    s32e    a1, a5, -12
    s32e    a2, a5,  -8
    s32e    a3, a5,  -4
    rfwo

/* +0x040: WindowUnderflow4 */
    .org _xt_vectors + 0x040
    l32e    a0, a5, -16
    l32e    a1, a5, -12
    l32e    a2, a5,  -8
    l32e    a3, a5,  -4
    rfwu

/* +0x080: WindowOverflow8 */
    .org _xt_vectors + 0x080
    s32e    a0, a9, -16
    l32e    a0, a1, -12
    s32e    a1, a9, -12
    s32e    a2, a9,  -8
    s32e    a3, a9,  -4
    s32e    a4, a0, -32
    s32e    a5, a0, -28
    s32e    a6, a0, -24
    s32e    a7, a0, -20
    rfwo

/* +0x0C0: WindowUnderflow8 */
    .org _xt_vectors + 0x0C0
    l32e    a0, a9, -16
    l32e    a1, a9, -12
    l32e    a2, a9,  -8
    l32e    a7, a1, -12
    l32e    a3, a9,  -4
    l32e    a4, a7, -32
    l32e    a5, a7, -28
    l32e    a6, a7, -24
    l32e    a7, a7, -20
    rfwu

/* +0x100: WindowOverflow12 */
    .org _xt_vectors + 0x100
    s32e    a0, a13, -16
    l32e    a0, a1,  -12
    s32e    a1, a13, -12
    s32e    a2, a13,  -8
    s32e    a3, a13,  -4
    s32e    a4, a0,  -48
    s32e    a5, a0,  -44
    s32e    a6, a0,  -40
    s32e    a7, a0,  -36
    s32e    a8, a0,  -32
    s32e    a9, a0,  -28
    s32e    a10, a0, -24
    s32e    a11, a0, -20
    rfwo

/* +0x140: WindowUnderflow12 */
    .org _xt_vectors + 0x140
    l32e    a0, a13, -16
    l32e    a1, a13, -12
    l32e    a2, a13,  -8
    l32e    a11, a1, -12
    l32e    a3, a13,  -4
    l32e    a4, a11, -48
    l32e    a5, a11, -44
    l32e    a6, a11, -40
    l32e    a7, a11, -36
    l32e    a8, a11, -32
    l32e    a9, a11, -28
    l32e    a10, a11, -24
    l32e    a11, a11, -20
    rfwu

/* +0x180..+0x2C0: High-level interrupt vectors (unexpected under NexRT). */
    .org _xt_vectors + 0x180
    j       _xt_unhandled
    .org _xt_vectors + 0x1C0
    j       _xt_unhandled
    .org _xt_vectors + 0x200
    j       _xt_unhandled
    .org _xt_vectors + 0x240
    j       _xt_unhandled
    .org _xt_vectors + 0x280
    j       _xt_unhandled
    .org _xt_vectors + 0x2C0
    j       _xt_unhandled

/* +0x300: KernelExceptionVector */
    .org _xt_vectors + 0x300
    wsr     a0, excsave1
    j       _xt_exc_dispatch

/* +0x340: UserExceptionVector */
    .org _xt_vectors + 0x340
    wsr     a0, excsave1
    j       _xt_exc_dispatch

/* +0x3C0: DoubleExceptionVector */
    .org _xt_vectors + 0x3C0
    j       _xt_unhandled

.section .text.context,"ax",@progbits
.literal_position
.align 4

_xt_unhandled:
    rsr     a6, exccause
    rsr     a7, epc1
    rsr     a8, excvaddr
    movi    a2, 0x00040027      /* WOE=1, UM=1, EXCM=0, INTLEVEL=7 */
    wsr     a2, ps
    rsync
    movi    a1, _stack_top - 16
    movi    a4, rtos_xtensa_fault
    callx4  a4
1:  waiti   7
    j       1b

/* Spills all 12 ancestor register windows (W+4..W+15) via 4 nested call12s. */
.align 4
_xt_spill_leaf:
    entry   a1, 32
    retw

.align 4
_xt_spill_lvl3:
    entry   a1, 32
    call12  _xt_spill_leaf
    retw

.align 4
_xt_spill_lvl2:
    entry   a1, 32
    call12  _xt_spill_lvl3
    retw

.align 4
_xt_spill_lvl1:
    entry   a1, 32
    call12  _xt_spill_lvl2
    retw

.align 4
_xt_exc_dispatch:
    /* Allocate 144-byte frame on interrupted thread's SP while PS.EXCM=1. */
    addi    a1, a1, -144
    s32i    a2, a1, 0x28
    s32i    a3, a1, 0x2C
    s32i    a4, a1, 0x30
    s32i    a5, a1, 0x34
    s32i    a6, a1, 0x38
    s32i    a7, a1, 0x3C
    s32i    a8, a1, 0x40
    s32i    a9, a1, 0x44
    s32i    a10, a1, 0x48
    s32i    a11, a1, 0x4C
    s32i    a12, a1, 0x50
    s32i    a13, a1, 0x54
    s32i    a14, a1, 0x58
    s32i    a15, a1, 0x5C

    /* Save original a0 (from excsave1) and original a1 (SP + 144). */
    rsr     a2, excsave1
    s32i    a2, a1, 0x20
    addi    a2, a1, 144
    s32i    a2, a1, 0x24

    /* Save special registers. */
    rsr     a2, epc1
    s32i    a2, a1, 0x00
    rsr     a3, ps
    s32i    a3, a1, 0x04
    rsr     a4, sar
    s32i    a4, a1, 0x08
    rsr     a4, lbeg
    s32i    a4, a1, 0x0C
    rsr     a4, lend
    s32i    a4, a1, 0x10
    rsr     a4, lcount
    s32i    a4, a1, 0x14
    rsr     a5, exccause
    s32i    a5, a1, 0x18

    /* Handle EXCCAUSE == 1 (syscall / yield) and EXCCAUSE == 4 (Level-1 IRQ). */
    movi    a4, 1
    beq     a5, a4, _xt_is_syscall
    movi    a4, 4
    beq     a5, a4, _xt_is_irq
    j       _xt_unhandled

_xt_is_syscall:
    /* Advance EPC1 past 3-byte syscall instruction. */
    addi    a2, a2, 3
    s32i    a2, a1, 0x00
    movi    a7, 1               /* NexRT yield cause = 1 */
    j       _xt_enter_kernel

_xt_is_irq:
    rsr     a2, interrupt
    rsr     a3, intenable
    and     a2, a2, a3
    beqz    a2, _xt_restore_only
    /* Find lowest set bit index n; pass cause = 0x80000000 | n. */
    movi    a3, 0
1:
    extui   a4, a2, 0, 1
    bnez    a4, 2f
    srli    a2, a2, 1
    addi    a3, a3, 1
    j       1b
2:
    movi    a7, 0x80000000
    or      a7, a7, a3

_xt_enter_kernel:
    /* Stash cause in frame[+0x1C] and frame pointer in excsave1 before spilling. */
    s32i    a7, a1, 0x1C
    wsr     a1, excsave1
    /* Restore window W's SP to original_SP so caller spills into [original_SP-16..]. */
    l32i    a1, a1, 0x24
    /* Leave EXCM=1 -> EXCM=0 with INTLEVEL=3 and WOE=1 so window spill runs cleanly. */
    movi    a2, 0x00040023
    wsr     a2, ps
    rsync

    call12  _xt_spill_lvl1

    /* Switch to per-CPU boot/exception stack (Core 0: _stack_top, Core 1: _stack1_top). */
    rsr     a2, prid
    extui   a2, a2, 13, 1
    movi    a1, _stack_top - 32
    beqz    a2, 3f
    movi    a1, _stack1_top - 32
3:
    movi    a0, 0
    rsr     a6, excsave1
    l32i    a7, a6, 0x1C
    movi    a4, rtos_trap
    callx4  a4

    /* Returned next thread's frame pointer is in a6. Move to a0 for restore. */
    movi    a2, 0x00040033      /* WOE=1, EXCM=1, UM=1, INTLEVEL=3 */
    wsr     a2, ps
    rsync
    mov     a0, a6

    /* Only the current window is valid after spilling all live windows. */
    rsr     a2, windowbase
    movi    a3, 1
    ssl     a2
    sll     a3, a3
    wsr     a3, windowstart
    rsync

    /* Restore special registers from frame (a0); keep EXCM=1 until rfe. */
    l32i    a2, a0, 0x00
    wsr     a2, epc1
    l32i    a2, a0, 0x04
    movi    a3, 0x10
    or      a2, a2, a3
    wsr     a2, ps
    l32i    a2, a0, 0x08
    wsr     a2, sar
    l32i    a2, a0, 0x0C
    wsr     a2, lbeg
    l32i    a2, a0, 0x10
    wsr     a2, lend
    l32i    a2, a0, 0x14
    wsr     a2, lcount
    rsync

    /* Restore a2..a15, then a1 and finally a0, and exit exception via rfe. */
    l32i    a2,  a0, 0x28
    l32i    a3,  a0, 0x2C
    l32i    a4,  a0, 0x30
    l32i    a5,  a0, 0x34
    l32i    a6,  a0, 0x38
    l32i    a7,  a0, 0x3C
    l32i    a8,  a0, 0x40
    l32i    a9,  a0, 0x44
    l32i    a10, a0, 0x48
    l32i    a11, a0, 0x4C
    l32i    a12, a0, 0x50
    l32i    a13, a0, 0x54
    l32i    a14, a0, 0x58
    l32i    a15, a0, 0x5C
    l32i    a1,  a0, 0x24
    l32i    a0,  a0, 0x20
    rfe

_xt_restore_only:
    mov     a0, a1
    l32i    a2, a0, 0x00
    wsr     a2, epc1
    l32i    a2, a0, 0x04
    movi    a3, 0x10
    or      a2, a2, a3
    wsr     a2, ps
    l32i    a2, a0, 0x08
    wsr     a2, sar
    l32i    a2, a0, 0x0C
    wsr     a2, lbeg
    l32i    a2, a0, 0x10
    wsr     a2, lend
    l32i    a2, a0, 0x14
    wsr     a2, lcount
    rsync
    l32i    a2,  a0, 0x28
    l32i    a3,  a0, 0x2C
    l32i    a4,  a0, 0x30
    l32i    a5,  a0, 0x34
    l32i    a6,  a0, 0x38
    l32i    a7,  a0, 0x3C
    l32i    a8,  a0, 0x40
    l32i    a9,  a0, 0x44
    l32i    a10, a0, 0x48
    l32i    a11, a0, 0x4C
    l32i    a12, a0, 0x50
    l32i    a13, a0, 0x54
    l32i    a14, a0, 0x58
    l32i    a15, a0, 0x5C
    l32i    a1,  a0, 0x24
    l32i    a0,  a0, 0x20
    rfe
