/* QEMU virt -bios none starts both harts. The ELF loader initializes
 * the release flag before either hart leaves reset. */
.section .boot_release,"aw"
.balign 4
release_flag: .word 0
.section .text.boot,"ax"
.global _start
_start:
#if RTOS_AMP_WARM_BOOT
 li t3,0
 j 5f
/* QEMU AMP software restart only. Keep the release flag and shared
 * mailbox intact. The caller abandons its stack and all local tasks. */
.global amp_warm_restart
amp_warm_restart:
 li t3,1
#endif
5:
 csrci mstatus,8
 csrw mie,zero
 csrr a0,mhartid
 li t0,2
 bgeu a0,t0,halt
 la sp,_boot_top
 slli t0,a0,13
 sub sp,sp,t0
#if !SECONDARY
 la t2,release_flag
 bnez a0,wait
#endif
 la t0,_bss_start
 la t1,_bss_end
1: bgeu t0,t1,2f
 sw zero,0(t0)
 addi t0,t0,4
 j 1b
2:
#if RTOS_AMP_WARM_BOOT
 bnez t3,run
#endif
#if !SECONDARY
#if !RTOS_SMP
 la t0,_mail_begin
 la t1,_mail_end
3: bgeu t0,t1,4f
 sw zero,0(t0)
 addi t0,t0,4
 j 3b
4:
#endif
 fence rw,w
 li t0,1
 sw t0,0(t2)
 j run
wait:
 lw t0,0(t2)
 beqz t0,wait
 fence r,rw
#if !RTOS_SMP
 la t0,peer_base
 jr t0
#endif
#endif
run:
 call multicore_main
halt:
 wfi
 j halt
