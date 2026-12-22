/* ARMv7-R (TI Sitara AM243x Cortex-R5F) vector table and dual-core startup. */
.syntax unified
.cpu cortex-r5
.arm

.section .vectors,"ax",%progbits
.align 6
.global r5f_vectors
r5f_vectors:
 ldr pc, [pc, #24]  /* Reset */
 ldr pc, [pc, #24]  /* Undefined */
 ldr pc, [pc, #24]  /* SVC */
 ldr pc, [pc, #24]  /* Prefetch Abort */
 ldr pc, [pc, #24]  /* Data Abort */
 nop                /* Reserved */
 ldr pc, [pc, #24]  /* IRQ */
 ldr pc, [pc, #24]  /* FIQ */

 .word _start
 .word rtos_r5f_fault
 .word r5f_svc_handler
 .word rtos_r5f_fault
 .word rtos_r5f_fault
 .word 0
 .word r5f_irq_handler
 .word rtos_r5f_fault

.section .text.start,"ax",%progbits
.global _start
.type _start,%function
_start:
 cpsid if, #0x1F            /* Disable IRQ/FIQ, enter SYS mode */

 /* Keep vectors at 0x00000000 (SCTLR.V = 0). */
 mrc p15, 0, r0, c1, c0, 0
 bic r0, r0, #(1 << 13)
 mcr p15, 0, r0, c1, c0, 0
 isb

 /* Select per-core stack in BTCM via MPIDR affinity bit 0. */
 mrc p15, 0, r4, c0, c0, 5
 and r4, r4, #1
 cmp r4, #0
 ldreq sp, =_stack_top
 ldrne sp, =_stack1_top
 bne .Lsecondary

 /* Zero .bss on Core 0 only. */
 ldr r0, =_sbss
 ldr r1, =_ebss
 mov r2, #0
1:
 cmp r0, r1
 strlo r2, [r0], #4
 blo 1b
 bl am243x_early_init
 bl main
 b .Lhalt

.Lsecondary:
#if RTOS_SMP
 bl rtos_start_secondary_c
#endif
.Lhalt:
 wfi
 b .Lhalt
