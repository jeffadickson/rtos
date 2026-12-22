/* Dual Cortex-M33 startup and vector tables for NXP FRDM-MCXN947.
 * Core 1 boots directly from arm_vectors_core1 via SYSCON->CPBOOT, so
 * (SCB->VTOR != arm_vectors) uniquely identifies Core 1 without extra hardware.
 */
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
 .rept 128
 .word External_Handler
 .endr

.section .vectors_core1,"a",%progbits
.align 10
.global arm_vectors_core1
arm_vectors_core1:
 .word _stack1_top
 .word mcxn947_core1_entry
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
 .rept 128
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
 bl mcxn947_early_init
 bl main
3:
 wfi
 b 3b

.global mcxn947_core1_entry
.type mcxn947_core1_entry,%function
.thumb_func
mcxn947_core1_entry:
 cpsid i
 ldr r0, =0xE000ED08        /* SCB->VTOR */
 ldr r1, =arm_vectors_core1
 str r1, [r0]
 dsb
 isb
 ldr r0, =_stack1_top
 msr msp, r0
#if RTOS_SMP
 bl rtos_start_secondary_c
#endif
4:
 wfi
 b 4b
