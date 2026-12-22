/* TI Hercules RM57L843 (dual-core lockstep Cortex-R5F, little-endian) startup.
 * 1. Initializes core & banked mode registers for CCM-R5F lockstep determinism.
 * 2. Runs hardware L2RAM ECC auto-init on cold power-on reset only (preserving .retained
 *    across warm DWWD watchdog, software, and external resets).
 * 3. Copies .data, zeroes .bss, runs rm57l_early_init(), and enters main().
 */
.syntax unified
.cpu cortex-r5
.arm

.section .vectors,"ax",%progbits
.align 6
.global rm57l_vectors
rm57l_vectors:
 ldr pc, [pc, #24]  /* Reset */
 ldr pc, [pc, #24]  /* Undefined */
 ldr pc, [pc, #24]  /* SVC */
 ldr pc, [pc, #24]  /* Prefetch Abort */
 ldr pc, [pc, #24]  /* Data Abort */
 nop                /* Reserved */
 ldr pc, [pc, #24]  /* IRQ */
 ldr pc, [pc, #24]  /* FIQ */

 .word _start
 .word rtos_rm57l_fault
 .word rm57l_svc_handler
 .word rtos_rm57l_fault
 .word rtos_rm57l_fault
 .word 0
 .word rm57l_irq_handler
 .word rtos_rm57l_fault

.section .text.start,"ax",%progbits
.global _start
.type _start,%function
_start:
 cpsid if, #0x1F

 /* Zero general-purpose registers for CCM-R5F lockstep matching. */
 mov r0, #0; mov r1, #0; mov r2, #0; mov r3, #0
 mov r4, #0; mov r5, #0; mov r6, #0; mov r7, #0
 mov r8, #0; mov r9, #0; mov r10, #0; mov r11, #0
 mov r12, #0; mov lr, #0

 /* Initialize banked sp/lr across exception modes before touching SRAM. */
 ldr r0, =_stack_top
 cps #0x11; mov sp, r0; mov lr, #0; mov r8, #0; mov r9, #0; mov r10, #0; mov r11, #0; mov r12, #0 /* FIQ */
 cps #0x12; mov sp, r0; mov lr, #0 /* IRQ */
 cps #0x17; mov sp, r0; mov lr, #0 /* ABT */
 cps #0x1B; mov sp, r0; mov lr, #0 /* UND */
 cps #0x13; mov sp, r0; mov lr, #0 /* SVC */
 cps #0x1F; mov sp, r0; mov lr, #0 /* SYS */

 /* Keep vectors at 0x00000000 (SCTLR.V = 0). */
 mrc p15, 0, r0, c1, c0, 0
 bic r0, r0, #(1 << 13)
 mcr p15, 0, r0, c1, c0, 0
 isb

 /* Cold-boot L2RAM ECC auto-init (skip on warm WDT/SW/nRST to preserve .retained). */
 ldr r0, =0xFFFFFFE4        /* SYSESR */
 ldr r1, [r0]
 ldr r2, =0x2018            /* WDRST(13) | SWRST(4) | EXTRST(3) */
 tst r1, r2
 bne .Lskip_ram_init

 ldr r0, =0xFFFFFF5C        /* MINITGCR */
 mov r1, #0x0A              /* Enable global memory auto-init */
 str r1, [r0]
 ldr r0, =0xFFFFFF60        /* MSINENA */
 mov r1, #1                 /* L2RAM bank */
 str r1, [r0]
 ldr r0, =0xFFFFFF68        /* MSTCGSTAT */
.Lwait_minit:
 ldr r1, [r0]
 tst r1, #(1 << 8)          /* MINIDONE */
 beq .Lwait_minit
 ldr r0, =0xFFFFFF5C        /* MINITGCR */
 mov r1, #0x05              /* Disable global memory auto-init */
 str r1, [r0]

.Lskip_ram_init:
 /* Copy .data from Flash (_sidata) to RAM (_sdata.._edata). */
 ldr r0, =_sidata
 ldr r1, =_sdata
 ldr r2, =_edata
.Lcopy_data:
 cmp r1, r2
 ldrlo r3, [r0], #4
 strlo r3, [r1], #4
 blo .Lcopy_data

 /* Zero .bss (_sbss.._ebss). */
 ldr r0, =_sbss
 ldr r1, =_ebss
 mov r2, #0
.Lzero_bss:
 cmp r0, r1
 strlo r2, [r0], #4
 blo .Lzero_bss

 bl rm57l_early_init
 bl main
.Lhalt:
 wfi
 b .Lhalt
