/* MT2 only. Bootstrap and trap code use kernel bank zero. The boot
 * continuation is discarded. No thread stack stores and no GPR spills. */
.section .text
.balign 64
.global rtos_vector
rtos_vector:
    csrr sp,mscratch
    li a0,0
    csrr a1,mcause
    call rtos_trap
    mret
