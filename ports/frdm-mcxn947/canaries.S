/* Cortex-M33 callee-saved and live-IRQ register survival canaries (pos + neg). */
.syntax unified
.cpu cortex-m33
.thumb

.section .text.arm_canaries,"ax",%progbits
.global rtos_arm_callee_canary
.global rtos_arm_irq_canary

.type rtos_arm_callee_canary,%function
.thumb_func
rtos_arm_callee_canary:
 push {r4-r11, lr}
 mov r12, r0
 ldr r4, =0x11223344
 ldr r5, =0x55667788
 ldr r6, =0x99AABBCC
 ldr r7, =0xDDEEFF01
 ldr r8, =0x13579BDF
 ldr r9, =0x2468ACE0
 ldr r10, =0xF0E1D2C3
 ldr r11, =0xA5A55A5A
 push {r12}
 bl rtos_arm_canary_park
 pop {r12}
 cmp r12, #0
 beq 1f
 add r5, r5, #1
1:
 ldr r0, =0x11223344; cmp r4, r0; bne 2f
 ldr r0, =0x55667788; cmp r5, r0; bne 2f
 ldr r0, =0x99AABBCC; cmp r6, r0; bne 2f
 ldr r0, =0xDDEEFF01; cmp r7, r0; bne 2f
 ldr r0, =0x13579BDF; cmp r8, r0; bne 2f
 ldr r0, =0x2468ACE0; cmp r9, r0; bne 2f
 ldr r0, =0xF0E1D2C3; cmp r10, r0; bne 2f
 ldr r0, =0xA5A55A5A; cmp r11, r0; bne 2f
 movs r0, #1
 pop {r4-r11, pc}
2:
 movs r0, #0
 pop {r4-r11, pc}

.type rtos_arm_irq_canary,%function
.thumb_func
rtos_arm_irq_canary:
 push {r4-r11, lr}
 mov r12, r0
 ldr r4, =0x31415926
 ldr r5, =0x27182818
 ldr r6, =0xCAFEBABE
 ldr r7, =0x0BADF00D
 ldr r8, =0xDEAD10CC
 ldr r9, =0xFEEDFACE
 ldr r10, =0x89ABCDEF
 ldr r11, =0x01234567
 push {r12}
 bl rtos_arm_canary_park
 pop {r12}
 cmp r12, #0
 beq 1f
 add r9, r9, #1
1:
 ldr r0, =0x31415926; cmp r4, r0; bne 2f
 ldr r0, =0x27182818; cmp r5, r0; bne 2f
 ldr r0, =0xCAFEBABE; cmp r6, r0; bne 2f
 ldr r0, =0x0BADF00D; cmp r7, r0; bne 2f
 ldr r0, =0xDEAD10CC; cmp r8, r0; bne 2f
 ldr r0, =0xFEEDFACE; cmp r9, r0; bne 2f
 ldr r0, =0x89ABCDEF; cmp r10, r0; bne 2f
 ldr r0, =0x01234567; cmp r11, r0; bne 2f
 movs r0, #1
 pop {r4-r11, pc}
2:
 movs r0, #0
 pop {r4-r11, pc}
