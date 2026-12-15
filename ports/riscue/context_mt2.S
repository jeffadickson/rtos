/* MT2 only. Bootstrap and trap code use kernel bank zero. The boot
 * continuation is discarded. No thread stack stores and no GPR spills. */
.section .text
.balign 64
.global rtos_vector
rtos_vector:
    csrr sp,mscratch
#if RTOS_MT3
    /* Bank zero has no caller to restore. A fast interrupt uses its own
     * bank and returns here with this kernel context still intact. */
    csrr a0,mcause
    tail rtos_mt3_trap
#else
    li a0,0
    csrr a1,mcause
    call rtos_trap
    mret
#endif

#if RTOS_MT66
/* Hardware discards the previous bank-zero continuation. No task
 * stack, GPR or trap record is touched on the chained path. */
.balign 4
.global rtos_mt66_vector
rtos_mt66_vector:
    csrr sp,mscratch
    tail rtos_mt66_trap
#endif
