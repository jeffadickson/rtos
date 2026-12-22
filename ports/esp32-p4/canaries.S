/* RV32 callee-saved (s0..s11) and live-IRQ register survival canaries (pos + neg). */
.section .text.p4_canaries,"ax",%progbits
.global rtos_rv32_callee_canary
.global rtos_rv32_irq_canary

.type rtos_rv32_callee_canary,%function
rtos_rv32_callee_canary:
 addi sp, sp, -64
 sw ra, 60(sp)
 sw s0, 56(sp)
 sw s1, 52(sp)
 sw s2, 48(sp)
 sw s3, 44(sp)
 sw s4, 40(sp)
 sw s5, 36(sp)
 sw s6, 32(sp)
 sw s7, 28(sp)
 sw s8, 24(sp)
 sw s9, 20(sp)
 sw s10, 16(sp)
 sw s11, 12(sp)
 sw a0, 8(sp)
 li s0,  0x11223344
 li s1,  0x55667788
 li s2,  0x99AABBCC
 li s3,  0xDDEEFF01
 li s4,  0x13579BDF
 li s5,  0x2468ACE0
 li s6,  0xF0E1D2C3
 li s7,  0xA5A55A5A
 li s8,  0x3C3CC3C3
 li s9,  0x7F00AA55
 li s10, 0x0F1E2D3C
 li s11, 0xCAFEBABE
 call rtos_rv32_canary_park
 lw t0, 8(sp)
 beqz t0, 1f
 addi s4, s4, 1
1:
 li t0, 0x11223344; bne s0, t0, 2f
 li t0, 0x55667788; bne s1, t0, 2f
 li t0, 0x99AABBCC; bne s2, t0, 2f
 li t0, 0xDDEEFF01; bne s3, t0, 2f
 li t0, 0x13579BDF; bne s4, t0, 2f
 li t0, 0x2468ACE0; bne s5, t0, 2f
 li t0, 0xF0E1D2C3; bne s6, t0, 2f
 li t0, 0xA5A55A5A; bne s7, t0, 2f
 li t0, 0x3C3CC3C3; bne s8, t0, 2f
 li t0, 0x7F00AA55; bne s9, t0, 2f
 li t0, 0x0F1E2D3C; bne s10, t0, 2f
 li t0, 0xCAFEBABE; bne s11, t0, 2f
 li a0, 1
 j 3f
2:
 li a0, 0
3:
 lw s11, 12(sp)
 lw s10, 16(sp)
 lw s9, 20(sp)
 lw s8, 24(sp)
 lw s7, 28(sp)
 lw s6, 32(sp)
 lw s5, 36(sp)
 lw s4, 40(sp)
 lw s3, 44(sp)
 lw s2, 48(sp)
 lw s1, 52(sp)
 lw s0, 56(sp)
 lw ra, 60(sp)
 addi sp, sp, 64
 ret

.type rtos_rv32_irq_canary,%function
rtos_rv32_irq_canary:
 addi sp, sp, -64
 sw ra, 60(sp)
 sw s0, 56(sp)
 sw s1, 52(sp)
 sw s2, 48(sp)
 sw s3, 44(sp)
 sw s4, 40(sp)
 sw s5, 36(sp)
 sw s6, 32(sp)
 sw s7, 28(sp)
 sw s8, 24(sp)
 sw s9, 20(sp)
 sw s10, 16(sp)
 sw s11, 12(sp)
 sw a0, 8(sp)
 li s0,  0x31415926
 li s1,  0x27182818
 li s2,  0xCAFEBABE
 li s3,  0x0BADF00D
 li s4,  0xDEAD10CC
 li s5,  0xFEEDFACE
 li s6,  0x89ABCDEF
 li s7,  0x01234567
 li s8,  0x13572468
 li s9,  0x97538642
 li s10, 0x55AA33CC
 li s11, 0x6996A55A
 call rtos_rv32_canary_park
 lw t0, 8(sp)
 beqz t0, 1f
 addi s9, s9, 1
1:
 li t0, 0x31415926; bne s0, t0, 2f
 li t0, 0x27182818; bne s1, t0, 2f
 li t0, 0xCAFEBABE; bne s2, t0, 2f
 li t0, 0x0BADF00D; bne s3, t0, 2f
 li t0, 0xDEAD10CC; bne s4, t0, 2f
 li t0, 0xFEEDFACE; bne s5, t0, 2f
 li t0, 0x89ABCDEF; bne s6, t0, 2f
 li t0, 0x01234567; bne s7, t0, 2f
 li t0, 0x13572468; bne s8, t0, 2f
 li t0, 0x97538642; bne s9, t0, 2f
 li t0, 0x55AA33CC; bne s10, t0, 2f
 li t0, 0x6996A55A; bne s11, t0, 2f
 li a0, 1
 j 3f
2:
 li a0, 0
3:
 lw s11, 12(sp)
 lw s10, 16(sp)
 lw s9, 20(sp)
 lw s8, 24(sp)
 lw s7, 28(sp)
 lw s6, 32(sp)
 lw s5, 36(sp)
 lw s4, 40(sp)
 lw s3, 44(sp)
 lw s2, 48(sp)
 lw s1, 52(sp)
 lw s0, 56(sp)
 lw ra, 60(sp)
 addi sp, sp, 64
 ret
