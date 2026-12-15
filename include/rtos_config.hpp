#pragma once
#include "rtos_cpp26.hpp"
#ifndef RTOS_DMA
#define RTOS_DMA 0
#endif
static_assert(RTOS_DMA==0 || RTOS_DMA==1);
#include <stdint.h>
#ifndef RTOS_MAX_THREADS
#define RTOS_MAX_THREADS 16
#endif
#ifndef RTOS_TICK_HZ
#define RTOS_TICK_HZ 1000
#endif
#ifndef RTOS_IDLE_STACK_BYTES
#define RTOS_IDLE_STACK_BYTES 1024
#endif
#ifndef RTOS_ROUND_ROBIN
#define RTOS_ROUND_ROBIN 1
#endif
#ifndef RTOS_METRICS
#define RTOS_METRICS 1
#endif
#ifndef RTOS_STACK_GUARD
#define RTOS_STACK_GUARD 1
#endif
#ifndef RTOS_STACK_WATERMARK
#define RTOS_STACK_WATERMARK 0
#endif
#ifndef RTOS_MTIME_ADDRESS
#define RTOS_MTIME_ADDRESS 0x0200bff8u
#endif
#ifndef RTOS_MTIMECMP_ADDRESS
#define RTOS_MTIMECMP_ADDRESS 0x02004000u
#endif
#ifndef RTOS_IPC_MAX_MESSAGE_BYTES
#define RTOS_IPC_MAX_MESSAGE_BYTES 128
#endif
static_assert(RTOS_IPC_MAX_MESSAGE_BYTES > 0 && RTOS_IPC_MAX_MESSAGE_BYTES <= 512,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_IPC_MAX_MESSAGE_BYTES", RTOS_IPC_MAX_MESSAGE_BYTES, 1u, 512u)));
#ifndef RTOS_MAX_HELD_MUTEXES
#define RTOS_MAX_HELD_MUTEXES 8
#endif
static_assert(RTOS_MAX_HELD_MUTEXES > 0 && RTOS_MAX_HELD_MUTEXES <= 255,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_MAX_HELD_MUTEXES", RTOS_MAX_HELD_MUTEXES, 1u, 255u)));
#ifndef RTOS_LOGGING
#define RTOS_LOGGING 0
#endif
#ifndef RTOS_SYNC
#define RTOS_SYNC 0
#endif
#ifndef RTOS_HW_PROTECT
#define RTOS_HW_PROTECT 0
#endif
#ifndef RTOS_BUDGET_WATCHDOG
#define RTOS_BUDGET_WATCHDOG 0
#endif
#ifndef RTOS_HW_SCHED
#define RTOS_HW_SCHED 0
#endif
#ifndef RTOS_HWSCHED_BASE
#define RTOS_HWSCHED_BASE 0x10010000u
#endif
#ifndef RTOS_RISCUE_BANKED
#define RTOS_RISCUE_BANKED 0
#endif
#ifndef RTOS_RISCUE_BANKS
#define RTOS_RISCUE_BANKS 8
#endif
static_assert(RTOS_SYNC == 0 || RTOS_SYNC == 1);
static_assert(RTOS_LOGGING == 0 || RTOS_LOGGING == 1);
static_assert(RTOS_MAX_THREADS >= 1 && RTOS_MAX_THREADS <= 255,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_MAX_THREADS", RTOS_MAX_THREADS, 1u, 255u)));
static_assert(RTOS_TICK_HZ > 0 && RTOS_TICK_HZ <= UINT32_MAX,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_TICK_HZ", RTOS_TICK_HZ, 1u, UINT32_MAX)));
static_assert(RTOS_IDLE_STACK_BYTES >= 512 && RTOS_IDLE_STACK_BYTES % 16 == 0,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_alignment_error("RTOS_IDLE_STACK_BYTES", RTOS_IDLE_STACK_BYTES, 16u)));
static_assert(RTOS_ROUND_ROBIN == 0 || RTOS_ROUND_ROBIN == 1);
static_assert(RTOS_METRICS == 0 || RTOS_METRICS == 1);
static_assert(RTOS_STACK_GUARD == 0 || RTOS_STACK_GUARD == 1);
static_assert(RTOS_STACK_WATERMARK == 0 || RTOS_STACK_WATERMARK == 1);
static_assert(RTOS_HW_PROTECT == 0 || RTOS_HW_PROTECT == 1);
static_assert(RTOS_BUDGET_WATCHDOG == 0 || RTOS_BUDGET_WATCHDOG == 1);
static_assert(RTOS_HW_SCHED == 0 || RTOS_HW_SCHED == 1);
static_assert(RTOS_RISCUE_BANKED == 0 || RTOS_RISCUE_BANKED == 1);
static_assert(RTOS_RISCUE_BANKS >= 1 && RTOS_RISCUE_BANKS <= 16,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_RISCUE_BANKS", RTOS_RISCUE_BANKS, 1u, 16u)));
static_assert(RTOS_MTIME_ADDRESS % 4 == 0 && RTOS_MTIMECMP_ADDRESS % 4 == 0);
static_assert(RTOS_HWSCHED_BASE % 4 == 0,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_alignment_error("RTOS_HWSCHED_BASE", RTOS_HWSCHED_BASE, 4u)));
static_assert(!RTOS_HW_SCHED || RTOS_MAX_THREADS <= 16,
              RTOS_DIAGNOSTIC(rtos::cpp26::format_range_error("RTOS_MAX_THREADS (HW_SCHED)", RTOS_MAX_THREADS, 1u, 16u)));
static_assert(!RTOS_RISCUE_BANKED || RTOS_HW_SCHED);

#ifndef RTOS_STORAGE
#define RTOS_STORAGE 0
#endif
static_assert(RTOS_STORAGE == 0 || RTOS_STORAGE == 1);
static_assert(!RTOS_LOGGING || RTOS_SYNC);

#ifndef RTOS_FLIGHT_BUILD
#define RTOS_FLIGHT_BUILD 0
#endif
#ifndef RTOS_BOOT
#define RTOS_BOOT 0
#endif
#ifndef RTOS_RM_PERIOD
#define RTOS_RM_PERIOD 0
#endif
#ifndef RTOS_POOL
#define RTOS_POOL 0
#endif
#ifndef RTOS_WORKQUEUE
#define RTOS_WORKQUEUE 0
#endif
#ifndef RTOS_CLOCK_EPOCH
#define RTOS_CLOCK_EPOCH 0
#endif
#ifndef RTOS_TICKLESS
#define RTOS_TICKLESS 0
#endif
#ifndef RTOS_TOPIC
#define RTOS_TOPIC 0
#endif
#ifndef RTOS_TRACE
#define RTOS_TRACE 0
#endif
// Zero compiles out ready-wait monitoring, including the TCB fields.
#ifndef RTOS_STARVATION_TICKS
#define RTOS_STARVATION_TICKS 0
#endif
static_assert(RTOS_STARVATION_TICKS >= 0 && RTOS_STARVATION_TICKS <= 0x7fffffff);
static_assert(!RTOS_STARVATION_TICKS || RTOS_TRACE, "Ready wait alerts require RTOS_TRACE");
#ifndef RTOS_MONITOR
#define RTOS_MONITOR 0
#endif
#ifndef RTOS_SCRIPT
#define RTOS_SCRIPT 0
#endif
#ifndef RTOS_CAMEO_EMBED
#define RTOS_CAMEO_EMBED 0
#endif
#ifndef RTOS_ELF_LOADER
#define RTOS_ELF_LOADER 0
#endif
#ifndef RTOS_AMP
#define RTOS_AMP 0
#endif

static_assert(RTOS_FLIGHT_BUILD == 0 || RTOS_FLIGHT_BUILD == 1);
static_assert(RTOS_BOOT == 0 || RTOS_BOOT == 1);
static_assert(RTOS_RM_PERIOD == 0 || RTOS_RM_PERIOD == 1);
static_assert(RTOS_POOL == 0 || RTOS_POOL == 1);
static_assert(RTOS_WORKQUEUE == 0 || RTOS_WORKQUEUE == 1);
static_assert(RTOS_CLOCK_EPOCH == 0 || RTOS_CLOCK_EPOCH == 1);
static_assert(RTOS_TICKLESS == 0 || RTOS_TICKLESS == 1);
static_assert(RTOS_TOPIC == 0 || RTOS_TOPIC == 1);
static_assert(RTOS_TRACE == 0 || RTOS_TRACE == 1);
static_assert(RTOS_MONITOR == 0 || RTOS_MONITOR == 1);
static_assert(RTOS_SCRIPT == 0 || RTOS_SCRIPT == 1);
static_assert(RTOS_CAMEO_EMBED == 0 || RTOS_CAMEO_EMBED == 1);
static_assert(RTOS_ELF_LOADER == 0 || RTOS_ELF_LOADER == 1);
static_assert(RTOS_AMP == 0 || RTOS_AMP == 1);

#ifndef RTOS_USER_MODE
#define RTOS_USER_MODE 0
#endif
#ifndef RTOS_USER_IO
#define RTOS_USER_IO 0
#endif
static_assert(!RTOS_USER_IO || RTOS_USER_MODE, "Scalar user I/O requires user mode");
#ifndef RTOS_CPU_COUNT
#define RTOS_CPU_COUNT 1
#endif
#ifndef RTOS_SMP
#define RTOS_SMP 0
#endif
static_assert(RTOS_CPU_COUNT == 1 || RTOS_CPU_COUNT == 2);
static_assert(RTOS_SMP == 0 || RTOS_SMP == 1);
static_assert(!RTOS_SMP || RTOS_CPU_COUNT == 2);
static_assert(RTOS_CPU_COUNT == 1 || (!RTOS_FLIGHT_BUILD && !RTOS_HW_SCHED &&
              !RTOS_TICKLESS && (!RTOS_HW_PROTECT || RTOS_USER_MODE)), "Unsupported multicore profile");

#ifndef RTOS_THREAD_POOL
#define RTOS_THREAD_POOL 0
#endif
#ifndef RTOS_NOTIFY_SLOTS
#define RTOS_NOTIFY_SLOTS 1
#endif
static_assert(RTOS_THREAD_POOL == 0 || RTOS_THREAD_POOL == 1);
static_assert(RTOS_USER_MODE == 0 || RTOS_USER_MODE == 1);
static_assert(RTOS_NOTIFY_SLOTS >= 1 && RTOS_NOTIFY_SLOTS <= 4);
static_assert(!RTOS_THREAD_POOL || (RTOS_SYNC && !RTOS_FLIGHT_BUILD && !RTOS_HW_SCHED),
              "Slot reuse requires software scheduling, synchronization and non-flight builds");
static_assert(!RTOS_USER_MODE || (RTOS_HW_PROTECT && !RTOS_HW_SCHED),
              "User tasks require a protected software port");
static_assert(!RTOS_HW_PROTECT || RTOS_STACK_GUARD, "Protected builds require stack sentinels");

#ifndef RTOS_POLL
#define RTOS_POLL 0
#endif
#ifndef RTOS_IRQ_LINES
#define RTOS_IRQ_LINES 1
#endif
static_assert(!RTOS_POLL || RTOS_SYNC, "PollSet requires synchronization");
static_assert(RTOS_IRQ_LINES >= 1 && RTOS_IRQ_LINES <= 1024);
#ifndef RTOS_CLIC_BASE
#define RTOS_CLIC_BASE 0
#endif
#if RTOS_CLIC_BASE
#if (!defined(__riscv) || __riscv_xlen != 32) && !defined(RTOS_TEST_CLIC_PORT)
#error Native CLIC requires RV32
#endif
static_assert(RTOS_CPU_COUNT == 1 && !RTOS_HW_SCHED && RTOS_IRQ_LINES > 16);
static_assert((RTOS_CLIC_BASE & 3) == 0 && RTOS_CLIC_BASE <= UINT32_MAX - 4*RTOS_IRQ_LINES);
#endif

// Independent research port. Keep the retired active_tid ABI unreachable.
#ifndef RTOS_MT2_BANKS
#define RTOS_MT2_BANKS 0
#endif
#ifndef RTOS_MT3
#define RTOS_MT3 0
#endif
#ifndef RTOS_MT3_CHECK
#define RTOS_MT3_CHECK 0
#endif
#ifndef RTOS_MT4
#define RTOS_MT4 0
#endif
#ifndef RTOS_MT5
#define RTOS_MT5 0
#endif
#ifndef RTOS_MT6
#define RTOS_MT6 0
#endif
static_assert(!RTOS_MT6 || RTOS_MT5, "MT6 requires the MT5 periodic clock");
#ifndef RTOS_MT61
#define RTOS_MT61 0
#endif
static_assert(!RTOS_MT61 || RTOS_MT6, "Direct bank switches require MT6");
#ifndef RTOS_MT62
#define RTOS_MT62 0
#endif
static_assert(!RTOS_MT62 || RTOS_MT61, "Resident bookkeeping requires direct transfers");
#ifndef RTOS_MT63
#define RTOS_MT63 0
#endif
static_assert(!RTOS_MT63 || RTOS_MT62, "MT6.3 requires resident bookkeeping");
#ifndef RTOS_MT64
#define RTOS_MT64 0
#endif
static_assert(!RTOS_MT64 || RTOS_MT63, "MT6.4 requires MT6.3 trap handling");
#ifndef RTOS_MT65
#define RTOS_MT65 0
#endif
static_assert(!RTOS_MT65 || RTOS_MT64, "MT6.5 requires MT6.4 timer claims");
#ifndef RTOS_MT66
#define RTOS_MT66 0
#endif
static_assert(!RTOS_MT66 || RTOS_MT65, "MT6.6 requires final poll authorization");
#ifndef RTOS_MT67
#define RTOS_MT67 0
#endif
static_assert(!RTOS_MT67 || RTOS_MT66, "MT6.7 requires the tail vector");
#ifndef RTOS_MT69
#define RTOS_MT69 0
#endif
static_assert(!RTOS_MT69 || RTOS_MT67, "MT6.9 requires the MT6.7 kernel");
static_assert(!RTOS_MT6 || RTOS_ROUND_ROBIN, "MT6 timer preemption uses rotating selection");
static_assert(!RTOS_MT5 || RTOS_MT4, "MT5 requires retained readiness");
static_assert(!RTOS_MT4 || (RTOS_MT3 && !RTOS_SYNC && !RTOS_TICKLESS &&
    !RTOS_BUDGET_WATCHDOG && !RTOS_STARVATION_TICKS), "MT4 requires the fixed MT3 profile");
static_assert(!RTOS_MT3 || RTOS_MT2_BANKS, "MT3 needs resident banks");
static_assert(!RTOS_MT3_CHECK || RTOS_MT3, "The differential oracle requires MT3");
#if RTOS_MT2_BANKS
#if !defined(__riscv) || __riscv_xlen != 32
#error MT2 requires RV32
#endif
static_assert(RTOS_MT2_BANKS==4 || RTOS_MT2_BANKS==8 || RTOS_MT2_BANKS==16 || RTOS_MT2_BANKS==32);
static_assert(RTOS_MAX_THREADS+1<=RTOS_MT2_BANKS, "Reserve one bank for idle");
static_assert(RTOS_CPU_COUNT==1 && !RTOS_HW_SCHED && !RTOS_HW_PROTECT &&
              !RTOS_THREAD_POOL && !RTOS_CLIC_BASE && RTOS_IRQ_LINES==1,
              "Resident contexts require fixed privileged single-hart scheduling");
#endif
