/* ESP32-S3 (Xtensa LX7) dual-core startup: _start (Core 0) and esp32s3_core1_entry (Core 1). */
.section .text.start,"ax",@progbits
.literal_position

.global _start
.type _start,@function
.align 4
_start:
    /* Disable interrupts (INTLEVEL=3), enable Windowed ABI (WOE=1) and UM=1. */
    movi    a2, 0x00040023
    wsr     a2, ps
    movi    a2, 0
    wsr     a2, intenable
    wsr     a2, windowbase
    movi    a2, 1
    wsr     a2, windowstart
    movi    a2, _xt_vectors
    wsr     a2, vecbase
    rsync

    movi    a1, _stack_top - 16

    /* Zero .bss. */
    movi    a2, _bss_start
    movi    a3, _bss_end
    movi    a4, 0
1:
    bgeu    a2, a3, 2f
    s32i    a4, a2, 0
    addi    a2, a2, 4
    j       1b
2:
    movi    a4, esp32s3_early_init
    callx4  a4
    movi    a4, main
    callx4  a4
3:
    waiti   3
    j       3b

.global esp32s3_core1_entry
.type esp32s3_core1_entry,@function
.align 4
esp32s3_core1_entry:
    movi    a2, 0x00040023
    wsr     a2, ps
    movi    a2, 0
    wsr     a2, intenable
    wsr     a2, windowbase
    movi    a2, 1
    wsr     a2, windowstart
    movi    a2, _xt_vectors
    wsr     a2, vecbase
    rsync

    movi    a1, _stack1_top - 16
#if RTOS_SMP
    movi    a4, rtos_start_secondary_c
    callx4  a4
#endif
4:
    waiti   3
    j       4b
