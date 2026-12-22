/* Dual-hart RV32IMAC startup for Espressif ESP32-P4 HP cores.
 * Hart 0 clears .bss, runs esp32p4_early_init(), and enters main().
 * Hart 1 enters rtos_start_secondary_c() when RTOS_SMP is enabled.
 */
.section .text.start,"ax",%progbits
.global _start
.global esp32p4_core1_entry
.option push
.option norelax

_start:
esp32p4_core1_entry:
 csrci mstatus, 8               /* Mask global MIE before touching state. */
 csrw mie, zero                 /* Mask legacy machine interrupt sources. */
 csrr t2, mhartid
 andi t2, t2, 1
 bnez t2, .Lhart1_stack
 la sp, _stack_top
 csrw mscratch, sp
 j .Lcheck_hart
.Lhart1_stack:
 la sp, _stack1_top
 csrw mscratch, sp
.Lcheck_hart:
 li gp, 0                       /* -msmall-data-limit=0: no GP relaxation. */
 li tp, 0
 bnez t2, .Lsecondary

 la t0, _bss_start
 la t1, _bss_end
1:
 beq t0, t1, 2f
 sw zero, 0(t0)
 addi t0, t0, 4
 j 1b
2:
 call esp32p4_early_init
 call main
 j .Lhalt

.Lsecondary:
#if RTOS_SMP
 call rtos_start_secondary_c
#endif
.Lhalt:
 wfi
 j .Lhalt
.option pop
