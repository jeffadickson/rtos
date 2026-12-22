/* ARMv7-R context switch for TI Sitara AM243x Cortex-R5F.
 *
 * Saved frame layout (16 words = 64 bytes, 8-byte aligned on SYS stack):
 *   +0x00..+0x30 : r0..r12
 *   +0x34        : lr (SYS)
 *   +0x38        : pc (pushed by srsdb)
 *   +0x3C        : cpsr (pushed by srsdb)
 */
.syntax unified
.cpu cortex-r5
.arm

.section .text.r5f_context,"ax",%progbits
.global r5f_svc_handler
.global r5f_irq_handler

.type r5f_svc_handler,%function
r5f_svc_handler:
 srsdb sp!, #0x1F           /* Save lr_svc and spsr_svc onto SYS stack */
 cps #0x1F                  /* Switch to SYS mode (IRQ remains masked) */
 push {r0-r12, lr}
 mov r0, sp                 /* arg0: saved frame pointer */
 mov r1, #11                /* arg1: yield cause = 11 */
 b r5f_enter_kernel

.type r5f_irq_handler,%function
r5f_irq_handler:
 sub lr, lr, #4             /* Adjust IRQ return PC */
 srsdb sp!, #0x1F           /* Save lr_irq and spsr_irq onto SYS stack */
 cps #0x1F
 push {r0-r12, lr}
 mov r0, sp                 /* arg0: saved frame pointer */
 ldr r2, =0x2FFF0020        /* TI VIM_ACTIRQ */
 ldr r1, [r2]
 ldr r3, =0x3FF
 and r1, r1, r3
 orr r1, r1, #0x80000000    /* cause = 0x80000000 | vim_irq_num */
 ldr r2, =0x2FFF0018        /* TI VIM_IRQVEC EOI acknowledge */
 str r1, [r2]

r5f_enter_kernel:
 mrc p15, 0, r2, c0, c0, 5
 and r2, r2, #1
 cmp r2, #0
 ldreq sp, =_stack_top
 ldrne sp, =_stack1_top
 bl rtos_trap
 mov sp, r0
 pop {r0-r12, lr}
 rfeia sp!                  /* Atomically restore PC and CPSR */
