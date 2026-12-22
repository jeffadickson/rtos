/* Register and IRQ canary probes for RP2350 Cortex-M33.
 * Positive return = 1; intentionally injected mismatch returns 0.
 */
.syntax unified
.cpu cortex-m33
.thumb
.section .text.arm_canaries,"ax",%progbits

.macro check_register reg,value
 ldr r0,=\value
 cmp \reg,r0
 bne .Lcallee_fail
.endm

.global rtos_arm_callee_canary
.type rtos_arm_callee_canary,%function
.thumb_func
rtos_arm_callee_canary:
 push {r4-r11,lr}
 sub sp,sp,#4
 str r0,[sp]
 ldr r4,=0x44444444
 ldr r5,=0x55555555
 ldr r6,=0x66666666
 ldr r7,=0x77777777
 ldr r8,=0x88888888
 ldr r9,=0x99999999
 ldr r10,=0xaaaaaaaa
 ldr r11,=0xbbbbbbbb
 svc 0
 bl rtos_arm_canary_park
 ldr r0,[sp]
 cbz r0,.Lcallee_check
 eor r7,r7,#1
.Lcallee_check:
 check_register r4,0x44444444
 check_register r5,0x55555555
 check_register r6,0x66666666
 check_register r7,0x77777777
 check_register r8,0x88888888
 check_register r9,0x99999999
 check_register r10,0xaaaaaaaa
 check_register r11,0xbbbbbbbb
 movs r0,#1
 b .Lcallee_return
.Lcallee_fail:
 movs r0,#0
.Lcallee_return:
 add sp,sp,#4
 pop {r4-r11,pc}
.size rtos_arm_callee_canary,.-rtos_arm_callee_canary
.ltorg

.global rtos_arm_irq_canary
.type rtos_arm_irq_canary,%function
.thumb_func
rtos_arm_irq_canary:
 push {r4-r11,lr}
 sub sp,sp,#76
 str r0,[sp,#60]
 ldr r0,=10000
 str r0,[sp,#64]
.Lirq_loop:
 ldr r0,=0x10101010
 ldr r1,=0x11111111
 ldr r2,=0x12121212
 ldr r3,=0x13131313
 ldr r4,=0x14141414
 ldr r5,=0x15151515
 ldr r6,=0x16161616
 ldr r7,=0x17171717
 ldr r8,=0x18181818
 ldr r9,=0x19191919
 ldr r10,=0x1a1a1a1a
 ldr r11,=0x1b1b1b1b
 ldr r12,=0x1c1c1c1c
 ldr lr,=0xeeeeeeee
 ldr r0,[sp,#60]
 cmp r0,#1
 bne .Lirq_flags
 eor r7,r7,#1
.Lirq_flags:
 cmp r0,#2
 beq .Lirq_bad_flags
 movs r0,#0
 subs r0,r0,#1
 b .Lirq_ready
.Lirq_bad_flags:
 movs r0,#0
 adds r0,r0,#1
.Lirq_ready:
 ldr r0,=0x10101010
.global rtos_arm_irq_live_begin
rtos_arm_irq_live_begin:
 .rept 64
 nop
 .endr
.global rtos_arm_irq_live_end
rtos_arm_irq_live_end:
 stmia sp,{r0-r12,lr}
 mrs r0,apsr
 str r0,[sp,#56]
 adr r1,.Lexpected
 mov r2,sp
 movs r3,#14
.Lirq_compare:
 ldr r0,[r1],#4
 ldr r4,[r2],#4
 cmp r0,r4
 bne .Lirq_fail
 subs r3,r3,#1
 bne .Lirq_compare
 ldr r0,[sp,#56]
 lsrs r0,r0,#28
 cmp r0,#8
 bne .Lirq_fail
 ldr r0,[sp,#64]
 subs r0,r0,#1
 str r0,[sp,#64]
 bne .Lirq_loop
 movs r0,#1
 b .Lirq_return
.Lirq_fail:
 movs r0,#0
.Lirq_return:
 add sp,sp,#76
 pop {r4-r11,pc}
.balign 4
.Lexpected:
 .word 0x10101010,0x11111111,0x12121212,0x13131313
 .word 0x14141414,0x15151515,0x16161616,0x17171717
 .word 0x18181818,0x19191919,0x1a1a1a1a,0x1b1b1b1b
 .word 0x1c1c1c1c,0xeeeeeeee
.size rtos_arm_irq_canary,.-rtos_arm_irq_canary
.ltorg
