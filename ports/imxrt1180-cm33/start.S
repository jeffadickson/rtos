/* NXP i.MX RT1180 Cortex-M33 startup and vector table. */
.syntax unified
.cpu cortex-m33
.thumb

.section .vectors,"a",%progbits
.align 10
.global arm_vectors
arm_vectors:
 .word _stack_top
 .word Reset_Handler
 .word rtos_arm_fault
 .word rtos_arm_fault
 .word rtos_arm_fault
 .word rtos_arm_fault
 .word rtos_arm_fault
 .word 0,0,0,0
 .word SVC_Handler
 .word rtos_arm_fault
 .word 0
 .word rtos_arm_fault
 .word SysTick_Handler
 .rept 240
 .word External_Handler
 .endr

.section .text.Reset_Handler,"ax",%progbits
.global Reset_Handler
.type Reset_Handler,%function
.thumb_func
Reset_Handler:
 cpsid i
 ldr r0, =_sdata
 ldr r1, =_edata
 ldr r2, =_sidata
1:
 cmp r0, r1
 ittt lo
 ldrlo r3, [r2], #4
 strlo r3, [r0], #4
 blo 1b
 ldr r0, =_sbss
 ldr r1, =_ebss
 movs r2, #0
2:
 cmp r0, r1
 itt lo
 strlo r2, [r0], #4
 blo 2b
 bl imxrt1180_early_init
 bl main
3:
 wfi
 b 3b
