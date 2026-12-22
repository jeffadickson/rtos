/* ARMv7-R context switch for TI Hercules RM57L843 lockstep Cortex-R5F.
 * Frame layout (16 words = 64 bytes on SYS stack):
 *   +0x00..+0x30 : r0..r12
 *   +0x34        : lr (SYS)
 *   +0x38        : pc (pushed by srsdb)
 *   +0x3C        : cpsr (pushed by srsdb)
 */
.syntax unified
.cpu cortex-r5
.arm

.section .text.rm57l_context,"ax",%progbits
.global rm57l_svc_handler
.global rm57l_irq_handler

.type rm57l_svc_handler,%function
rm57l_svc_handler:
 srsdb sp!, #0x1F
 cps #0x1F
 push {r0-r12, lr}
 mov r0, sp
 mov r1, #11                /* yield cause = 11 */
 b rm57l_enter_kernel

.type rm57l_irq_handler,%function
rm57l_irq_handler:
 sub lr, lr, #4
 srsdb sp!, #0x1F
 cps #0x1F
 push {r0-r12, lr}
 ldr r2, =0xFFFFFE00        /* VIM_IRQINDEX (1-based; 0 = spurious) */
 ldr r1, [r2]
 cmp r1, #0
 beq .Lspurious
 sub r1, r1, #1             /* Convert to 0-based VIM channel ID */
 orr r1, r1, #0x80000000
 mov r0, sp

rm57l_enter_kernel:
 ldr sp, =_stack_top
 bl rtos_trap
 mov sp, r0
.Lspurious:
 pop {r0-r12, lr}
 rfeia sp!
