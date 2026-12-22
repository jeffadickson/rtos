/* Cortex-M33 integer context switch for Raspberry Pi Pico 2 W (RP2350).
 * Hardware saves r0-r3,r12,lr,pc,xPSR on PSP (MSP for initial bootstrap).
 * Software prefixes BASEPRI, EXC_RETURN and r4-r11: 18 words / 72 bytes.
 * Handler C++ runs on each core's dedicated MSP; application frames on PSP.
 * SVC priority 0 permits synchronous blocking with BASEPRI=0x80; TIMER0 and
 * SIO_IRQ_BELL share priority 0x80; SIO_IRQ_FIFO runs at 0x40 in RAM so
 * Core 1 can safely park during Core 0 QSPI flash erase/program.
 */
.syntax unified
.cpu cortex-m33
.thumb

.section .text.arm_context,"ax",%progbits
.global SVC_Handler
.global SysTick_Handler
.global External_Handler
.type SVC_Handler,%function
.thumb_func
SVC_Handler:
 movs r1,#11
 b arm_context

.type SysTick_Handler,%function
.thumb_func
SysTick_Handler:
 movs r1,#15
 b arm_context

.type External_Handler,%function
.thumb_func
External_Handler:
 mrs r1,ipsr
arm_context:
#if RTOS_USER_MODE
 tst lr,#4
 beq 1f
 push {r0,r1,r2,lr}
 mrs r0,psp
 bl rtos_valid_psp
 cmp r0,#0
 pop {r0,r1,r2,lr}
 beq MemManage_Handler
1:
#endif
 tst lr,#4
 ite eq
 mrseq r0,msp
 mrsne r0,psp
 stmdb r0!,{r4-r11}
 mrs r2,basepri
 mov r3,lr
 stmdb r0!,{r2,r3}
 tst lr,#4
 it eq
 msreq msp,r0
 b dispatch

#if RTOS_USER_MODE
.global MemManage_Handler
.type MemManage_Handler,%function
.thumb_func
MemManage_Handler:
 tst lr,#4
 beq rtos_arm_fault
 movs r0,#0
 movs r1,#4
#endif

dispatch:
 movs r2,#0x80
 msr basepri_max,r2
 dsb
 isb
 push {r3,lr}
 bl rtos_trap
 pop {r3,lr}
 ldmia r0!,{r2,r3}
 ldmia r0!,{r4-r11}
 msr psp,r0
 msr basepri,r2
 dsb
 isb
 bx r3

/* RAM-resident SIO_IRQ_FIFO handler for Core 1 QSPI flash lockout. */
.section .time_critical.sio_fifo,"ax",%progbits
.global SIO_FIFO_Handler
.type SIO_FIFO_Handler,%function
.thumb_func
SIO_FIFO_Handler:
#if RTOS_SMP
 push {r4,lr}
 bl rp2350_flash_lockout_isr
 pop {r4,pc}

.weak rp2350_flash_lockout_isr
.type rp2350_flash_lockout_isr,%function
.thumb_func
rp2350_flash_lockout_isr:
 bx lr
#else
 b rtos_arm_fault
#endif
