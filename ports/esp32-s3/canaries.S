/* Xtensa LX7 register & live-IRQ survival canaries (positive and negative probes). */
.section .text.canaries,"ax",@progbits
.literal_position

.global rtos_xtensa_callee_canary
.type rtos_xtensa_callee_canary,@function
.align 4
rtos_xtensa_callee_canary:
    entry   a1, 32
    movi    a4,  0x11223344
    movi    a5,  0x55667788
    movi    a6,  0x99AABBCC
    movi    a7,  0xDDEEFF01
    movi    a8,  0x13579BDF
    movi    a9,  0x2468ACE0
    movi    a10, 0xF0E1D2C3
    movi    a11, 0xA5A55A5A
    movi    a12, rtos_xtensa_canary_park
    callx12 a12
    beqz    a2, 1f
    addi    a5, a5, 1           /* negative probe: inject corruption */
1:
    movi    a3, 0x11223344
    bne     a4, a3, 2f
    movi    a3, 0x55667788
    bne     a5, a3, 2f
    movi    a3, 0x99AABBCC
    bne     a6, a3, 2f
    movi    a3, 0xDDEEFF01
    bne     a7, a3, 2f
    movi    a3, 0x13579BDF
    bne     a8, a3, 2f
    movi    a3, 0x2468ACE0
    bne     a9, a3, 2f
    movi    a3, 0xF0E1D2C3
    bne     a10, a3, 2f
    movi    a3, 0xA5A55A5A
    bne     a11, a3, 2f
    movi    a2, 1
    retw
2:
    movi    a2, 0
    retw

.global rtos_xtensa_irq_canary
.type rtos_xtensa_irq_canary,@function
.align 4
rtos_xtensa_irq_canary:
    entry   a1, 32
    movi    a4,  0x31415926
    movi    a5,  0x27182818
    movi    a6,  0xCAFEBABE
    movi    a7,  0x0BADF00D
    movi    a8,  0xDEAD10CC
    movi    a9,  0xFEEDFACE
    movi    a10, 0x89ABCDEF
    movi    a11, 0x01234567
    movi    a12, rtos_xtensa_canary_park
    callx12 a12
    beqz    a2, 1f
    addi    a9, a9, 1           /* negative probe: inject corruption */
1:
    movi    a3, 0x31415926
    bne     a4, a3, 2f
    movi    a3, 0x27182818
    bne     a5, a3, 2f
    movi    a3, 0xCAFEBABE
    bne     a6, a3, 2f
    movi    a3, 0x0BADF00D
    bne     a7, a3, 2f
    movi    a3, 0xDEAD10CC
    bne     a8, a3, 2f
    movi    a3, 0xFEEDFACE
    bne     a9, a3, 2f
    movi    a3, 0x89ABCDEF
    bne     a10, a3, 2f
    movi    a3, 0x01234567
    bne     a11, a3, 2f
    movi    a2, 1
    retw
2:
    movi    a2, 0
    retw
