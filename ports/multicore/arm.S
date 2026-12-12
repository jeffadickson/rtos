/* QEMU virt EL1h, GICv2, PSCI via HVC. The raw image starts at RAM+512K. */
.section .text.boot,"ax"
.global _start
_start:
#if RTOS_AMP_WARM_BOOT
 mov x4,#0
 b 5f
/* Stop this CPU's timer and abandon private state. Never restart the
 * live peer or clear the shared mailbox on a local software restart. */
.global amp_warm_restart
amp_warm_restart:
 msr daifset,#15
 msr cntp_ctl_el0,xzr
 isb
 mov x4,#1
#endif
5:
 msr daifset,#15
 ldr x0, =_bss_start
 ldr x1, =_bss_end
1: cmp x0,x1
 b.hs 2f
 str xzr,[x0],#8
 b 1b
2:
#if RTOS_AMP_WARM_BOOT
 dsb sy
 cbnz x4,secondary
#endif
#if !RTOS_SMP && !SECONDARY
 ldr x0, =_mail_begin
 ldr x1, =_mail_end
3: cmp x0,x1
 b.hs 4f
 str xzr,[x0],#8
 b 3b
4:
#endif
 dsb sy
#if !SECONDARY
 ldr x0, =0xc4000003       /* PSCI CPU_ON, 64-bit entry */
 mov x1,#1
#if RTOS_SMP
 adr x2,secondary
#else
 ldr x2, =peer_base
#endif
 mov x3,#0
 hvc #0
 cbnz x0,failed
#endif
secondary:
 msr daifset,#15
 mrs x0,mpidr_el1
 and x0,x0,#255
 ldr x1, =_boot_top
 sub x1,x1,x0,lsl #13
 mov sp,x1
 bl multicore_main
failed:
 wfi
 b failed
.ltorg

/* Current EL, SPx, synchronous and IRQ slots. All other exceptions halt. */
.balign 2048
.global vectors
vectors:
.rept 4
 b failed
 .balign 128
.endr
 b sync_entry
 .balign 128
 b irq_entry
 .balign 128
#if RTOS_USER_MODE
.rept 2
 b failed
 .balign 128
.endr
 b lower_sync
 .balign 128
 b irq_entry
 .balign 128
.rept 6
#else
.rept 10
#endif
 b failed
 .balign 128
.endr

#if RTOS_USER_MODE
lower_sync:
 sub sp,sp,#272
 stp x0,x1,[sp]
 mrs x1,esr_el1
 lsr x1,x1,#26
 cmp x1,#0x15
 mov x0,#11
 mov x1,#4
 csel x1,x0,x1,eq
 b save
#endif
sync_entry:
 sub sp,sp,#272
 stp x0,x1,[sp]
 mrs x1,esr_el1
 lsr x1,x1,#26
 cmp x1,#0x15
 b.ne failed
 mov x1,#11
 b save
irq_entry:
 sub sp,sp,#272
 stp x0,x1,[sp]
 ldr x0,=0x0801000c
 ldr w1,[x0]
 and w0,w1,#1023
 cmp w0,#1
 b.eq save
 cmp w0,#30
 b.ne failed
save:
 stp x2, x3, [sp, #16]
 stp x4, x5, [sp, #32]
 stp x6, x7, [sp, #48]
 stp x8, x9, [sp, #64]
 stp x10, x11, [sp, #80]
 stp x12, x13, [sp, #96]
 stp x14, x15, [sp, #112]
 stp x16, x17, [sp, #128]
 stp x18, x19, [sp, #144]
 stp x20, x21, [sp, #160]
 stp x22, x23, [sp, #176]
 stp x24, x25, [sp, #192]
 stp x26, x27, [sp, #208]
 stp x28, x29, [sp, #224]
 mrs x2,elr_el1
 mrs x3,spsr_el1
 stp x30,x2,[sp,#240]
 str x3,[sp,#256]
 mov x0,sp
 mrs x2,tpidr_el1
#if RTOS_USER_MODE
 /* TLS is unsupported. Do not carry user-writable scratch state into
    another thread or the scheduler. */
 msr tpidr_el0,xzr
 mrs x4,sp_el0
 str x4,[sp,#264]
 /* A lower-EL frame already occupies the top of this CPU's trap stack. */
 tst x3,#15
 b.eq 7f
#endif
 mov sp,x2
7:
 mov x19,x1                /* Preserved on this CPU's private trap stack. */
 and w1,w1,#1023
 bl rtos_trap
 cmp x19,#4
 b.eq restore
 cmp x19,#11
 b.eq restore
 dsb sy
 ldr x1,=0x08010010
 str w19,[x1]
restore:
 clrex
 mov sp,x0
 ldp x30,x2,[sp,#240]
 ldr x3,[sp,#256]
 msr elr_el1,x2
 msr spsr_el1,x3
 ldp x2, x3, [sp, #16]
 ldp x4, x5, [sp, #32]
 ldp x6, x7, [sp, #48]
 ldp x8, x9, [sp, #64]
 ldp x10, x11, [sp, #80]
 ldp x12, x13, [sp, #96]
 ldp x14, x15, [sp, #112]
 ldp x16, x17, [sp, #128]
 ldp x18, x19, [sp, #144]
 ldp x20, x21, [sp, #160]
 ldp x22, x23, [sp, #176]
 ldp x24, x25, [sp, #192]
 ldp x26, x27, [sp, #208]
 ldp x28, x29, [sp, #224]
#if RTOS_USER_MODE
 mrs x0,spsr_el1
 tst x0,#15
 b.ne 8f
 mov x0,sp
 ldr x1,[x0,#264]
 msr sp_el0,x1
 mrs x1,tpidr_el1
 mov sp,x1
 ldp x0,x1,[x0]
 eret
8:
#endif
 ldp x0,x1,[sp]
 add sp,sp,#272
 eret
