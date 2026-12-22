/* Cortex-M33 integer context switch for NXP FRDM-MCXN947.
 * 18-word / 72-byte saved frame (BASEPRI, EXC_RETURN, r4-r11 + hardware frame).
 */
.syntax unified
.cpu cortex-m33
.thumb

.section .text.arm_context,"ax",%progbits
.global SVC_Handler
.global SysTick_Handler
.global External_Handler
.type SVC_Handler,%function
.thumb_func
SVC_Handler:
 movs r1, #11
 b arm_context

.type SysTick_Handler,%function
.thumb_func
SysTick_Handler:
 movs r1, #15
 b arm_context

.type External_Handler,%function
.thumb_func
External_Handler:
 mrs r1, ipsr
arm_context:
 tst lr, #4
 ite eq
 mrseq r0, msp
 mrsne r0, psp
 stmdb r0!, {r4-r11}
 mrs r2, basepri
 mov r3, lr
 stmdb r0!, {r2, r3}
 tst lr, #4
 it eq
 msreq msp, r0
 movs r2, #0x80
 msr basepri_max, r2
 dsb
 isb
 push {r3, lr}
 bl rtos_trap
 pop {r3, lr}
 ldmia r0!, {r2, r3}
 ldmia r0!, {r4-r11}
 msr psp, r0
 msr basepri, r2
 dsb
 isb
 bx r3
