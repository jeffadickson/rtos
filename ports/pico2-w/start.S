/* Raspberry Pi Pico 2 W (RP2350 Cortex-M33) startup and IMAGE_DEF header.
 * Copies .time_critical and .data from XIP Flash to SRAM, zeroes .bss,
 * brings up clocks/UART0/GPIO via rp2350_early_init, and enters main().
 * Zero libc startup, zero constructors, zero heap.
 */
.syntax unified
.cpu cortex-m33
.thumb

.section .vectors,"ax",%progbits
.balign 256
.global arm_vectors
arm_vectors:
 .word _stack_top            /* 0: Initial MSP for Core 0. */
 .word Reset_Handler         /* 1: Reset vector. */
 .word rtos_arm_fault        /* 2: NMI */
 .word rtos_arm_fault        /* 3: HardFault */
#if RTOS_USER_MODE
 .word MemManage_Handler     /* 4: MemManage (user-mode isolation) */
#else
 .word rtos_arm_fault        /* 4: MemManage */
#endif
 .word rtos_arm_fault        /* 5: BusFault */
 .word rtos_arm_fault        /* 6: UsageFault */
 .word rtos_arm_fault        /* 7: SecureFault */
 .word 0                     /* 8: Reserved */
 .word 0                     /* 9: Reserved */
 .word 0                     /* 10: Reserved */
 .word SVC_Handler           /* 11: SVCall */
 .word rtos_arm_fault        /* 12: DebugMonitor */
 .word 0                     /* 13: Reserved */
 .word rtos_arm_fault        /* 14: PendSV (unused) */
 .word SysTick_Handler       /* 15: SysTick (unused; TIMER0 drives ticks) */
 /* RP2350 NVIC IRQ 0..51 (52 lines). IRQ 25 (SIO_IRQ_FIFO) uses RAM-resident
    handler so Core 1 can safely park during Core 0 QSPI flash erase/program. */
 .rept 25
 .word External_Handler
 .endr
 .word SIO_FIFO_Handler      /* IRQ 25: SIO_IRQ_FIFO (RAM lockout / IPC) */
 .rept 26
 .word External_Handler      /* IRQ 26..51 */
 .endr

/* Mandatory RP2350 BootROM IMAGE_DEF block within first 4 KiB of Flash.
 * PICOBIN_BLOCK_MARKER_START (0xFFFFDED3)
 * 1BS_IMAGE_TYPE (0x42), size=1 word, EXE(0x1)|S(0x20)|ARM(0x000)|RP2350(0x1000) = 0x1021
 * 2BS_LAST (0xFF), total_words=1, pad=0
 * next_block_offset=0 (single-block self-loop)
 * PICOBIN_BLOCK_MARKER_END (0xAB123579)
 */
.section .embedded_block,"a",%progbits
.p2align 2
.global pico2w_image_def
pico2w_image_def:
 .word 0xffffded3
 .byte 0x42, 0x01
 .hword 0x1021
 .byte 0xff
 .hword 0x0001
 .byte 0x00
 .word 0x00000000
 .word 0xab123579

.section .text.start,"ax",%progbits
.global Reset_Handler
.type Reset_Handler,%function
.thumb_func
Reset_Handler:
 cpsid i
 movs r0,#0
 msr msplim,r0
 /* Copy .time_critical LMA -> VMA. */
 ldr r0,=_time_critical_load
 ldr r1,=_time_critical_start
 ldr r2,=_time_critical_end
1: cmp r1,r2
 bhs 2f
 ldr r3,[r0],#4
 str r3,[r1],#4
 b 1b
 /* Copy .data LMA -> VMA. */
2: ldr r0,=_data_load
 ldr r1,=_data_start
 ldr r2,=_data_end
3: cmp r1,r2
 bhs 4f
 ldr r3,[r0],#4
 str r3,[r1],#4
 b 3b
 /* Zero .bss. */
4: ldr r0,=_bss_start
 ldr r1,=_bss_end
 movs r2,#0
5: cmp r0,r1
 bhs 6f
 str r2,[r0],#4
 b 5b
6: bl rp2350_early_init
 cpsie i
 bl main
 b rtos_arm_fault

#if RTOS_SMP
.global pico2w_core1_entry
.type pico2w_core1_entry,%function
.thumb_func
pico2w_core1_entry:
 cpsid i
 movs r0,#0
 msr msplim,r0
 cpsie i
 bl rtos_start_secondary_c
 b rtos_arm_fault
#endif
