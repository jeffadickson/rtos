/** @file
 * @brief 8-thread stress and continuous soak suite for Tang 20K Z80 SoCs.
 *
 * Runs strictly with boot-static storage inside 48 KiB ROM + 16 KiB RAM over
 * the onboard 115200 8N1 USB-UART (ports 0x00/0x02) using NexRT's zero-heap
 * queued rtos::Logger::printf drained by a dedicated high-priority thread.
 * Verifies .data copy, ROM write protection, external IRQ fan-in, callee and
 * live IRQ register/shadow canaries (positive and negative probes), PreemptLock,
 * AtomicU32, priority inheritance under an active medium-priority CPU hog,
 * contended multi-producer FIFO + mutex IPC, semaphore ping-pong, direct
 * thread notifications, concurrent worker logging, 64-bit timer monotonicity,
 * and stack guards/watermarks across 9 threads (8 app + idle), then loops in
 * continuous soak mode with interactive UART/button controls.
 */
#include "rtos_ipc.hpp"
#include <stdarg.h>

#if !RTOS_LOGGING
#error "examples/z80_tang20k.cpp requires RTOS_LOGGING=ON"
#endif

extern "C" uint8_t rtos_z80_in(uint8_t port);
extern "C" void rtos_z80_out(uint8_t port, uint8_t value);
extern "C" uint8_t rtos_z80_callee_canary(uint8_t inject);
extern "C" uint8_t rtos_z80_irq_canary(uint8_t inject);

/// Called by ports/z80/canaries.S while callee-saved IX holds its canary.
extern "C" void rtos_z80_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

#ifdef RTOS_Z80_TIMER_HZ
constexpr uint32_t kTimerHz = RTOS_Z80_TIMER_HZ;
#else
constexpr uint32_t kTimerHz = 27'000'000u;
#endif
constexpr uint32_t kCyclesPerMs = kTimerHz / 1000u;

constexpr uint8_t kPortUartData = 0x00u;
constexpr uint8_t kPortStatus = 0x01u;
constexpr uint8_t kPortUartStatus = 0x02u;
constexpr uint8_t kPortLedUser = 0x03u;
constexpr uint8_t kPortExtIrqEnable = 0x12u;
constexpr uint8_t kPortExtIrqPending = 0x13u;
constexpr uint8_t kPortExtIrqAck = 0x14u;

constexpr uint32_t kIrqSwBit = 1u;
constexpr uint32_t kIrqRxBit = 2u;
constexpr uint32_t kIrqBtnBit = 4u;

constexpr uint32_t kPhasePiLocked = 1u;
constexpr uint32_t kPhasePiLowDone = 2u;
constexpr uint32_t kPhasePiHighDone = 4u;
constexpr uint32_t kPhaseHogDone = 8u;
constexpr uint32_t kPhaseProd0Done = 16u;
constexpr uint32_t kPhaseProd1Done = 32u;
constexpr uint32_t kPhaseConsDone = 64u;
constexpr uint32_t kAllPhaseBits = kPhasePiLocked | kPhasePiLowDone | kPhasePiHighDone |
                                   kPhaseHogDone | kPhaseProd0Done | kPhaseProd1Done |
                                   kPhaseConsDone;

constexpr uint32_t kFifoPerProd = 48u;
constexpr uint32_t kTokenRounds = 32u;
constexpr uint32_t kDataMagic = 0xA55A1234u;
constexpr uint32_t kDataMutated = 0x5AA54321u;
constexpr size_t kCoordStackBytes = 1024u;
constexpr size_t kProdStackBytes = 640u;
constexpr size_t kWorkerStackBytes = 512u;
constexpr size_t kAppThreads = 8u;
constexpr size_t kTotalThreads = kAppThreads + 1u;

// Initialized .data global proving start.S copied LMA (ROM) -> VMA (RAM).
static volatile uint32_t data_canary = kDataMagic;

static rtos::Thread threads[kAppThreads];
static rtos::Stack<kCoordStackBytes> coord_stack;
static rtos::Stack<kProdStackBytes> prod_stacks[2];
static rtos::Stack<kWorkerStackBytes> worker_stacks[kAppThreads - 3u];
static rtos::ThreadInfo rows[kTotalThreads];

struct Item {
    uint16_t prod;
    uint16_t seq;
    uint32_t hash;
};

static rtos::Logger<8, 80> logger;
static rtos::Semaphore log_kick(0u, 8u);
static volatile uint32_t uart_tx_bytes{};

static rtos::Queue<Item, 8> fifo;
static rtos::Mutex pi_mutex;
static rtos::Mutex stats_mutex;
static rtos::Semaphore pi_low_go(0u, 1u);
static rtos::Semaphore pi_high_go(0u, 1u);
static rtos::Semaphore hog_go(0u, 1u);
static rtos::Semaphore prod0_go(0u, 1u);
static rtos::Semaphore prod1_go(0u, 1u);
static rtos::Semaphore cons_go(0u, 1u);
static rtos::Semaphore ping(1u, 1u);
static rtos::Semaphore pong(0u, 1u);
static rtos::EventFlags phase;
static rtos::EventFlags irq_events;
static rtos::AtomicU32 stop_hog;
static rtos::AtomicU32 hog_iters;
static rtos::AtomicU32 atomic_ops;

static volatile uint32_t pi_donated{};
static volatile uint32_t pi_req_ts{};
static volatile uint32_t pi_lat_last{};
static volatile uint32_t pi_lat_min = 0xFFFFFFFFu;
static volatile uint32_t pi_lat_max{};
static volatile uint32_t fifo_produced{};
static volatile uint32_t fifo_consumed{};
static volatile uint32_t hog_acc{};
static volatile uint32_t total_irqs{};

static uint32_t run_count{};
static uint32_t total_msgs{};
static uint32_t total_tokens{};
static bool soak_enabled = true;
static uint8_t led_state{};

// Raw polled UART output reserved strictly for fatal error reporting.
void raw_put_char(char ch) {
    while ((rtos_z80_in(kPortUartStatus) & 0x01u) == 0u) {}
    rtos_z80_out(kPortUartData, static_cast<uint8_t>(ch));
}

void raw_put_str(const char* text) {
    while (*text) {
        const char ch = *text++;
        if (ch == '\n') raw_put_char('\r');
        raw_put_char(ch);
    }
}

void flush_uart() {
    while ((rtos_z80_in(kPortUartStatus) & 0x02u) == 0u) {}
}

[[noreturn]] void fail(const char* message) {
    raw_put_str("FAIL: ");
    raw_put_str(message);
    raw_put_str("\n");
    flush_uart();
    rtos_z80_out(kPortStatus, 1u);
    for (;;) asm volatile("halt" ::: "memory");
}

void check(bool condition, const char* message) {
    if (!condition) fail(message);
}

int uart_sink(void*, const char* data, size_t len) {
    size_t written = 0u;
    while (written < len && (rtos_z80_in(kPortUartStatus) & 0x01u) != 0u) {
        rtos_z80_out(kPortUartData, static_cast<uint8_t>(data[written++]));
    }
    uart_tx_bytes = uart_tx_bytes + static_cast<uint32_t>(written);
    return static_cast<int>(written);
}

void uart_drain_worker(void*) {
    for (;;) {
        (void)log_kick.acquire(2u);
        for (;;) {
            const uint32_t before = uart_tx_bytes;
            const auto r = logger.drain(uart_sink, nullptr, 64u);
            if (r == rtos::Result::empty) break;
            if (r == rtos::Result::ok) continue;
            if (r == rtos::Result::busy) {
                if (uart_tx_bytes == before) (void)rtos::sleep_for(1u);
                continue;
            }
            fail("uart drain");
        }
    }
}

__attribute__((format(printf, 1, 2)))
void log_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    rtos::LogResult res{};
    for (unsigned attempt = 0u; attempt < 50u; ++attempt) {
        res = logger.vprintf(fmt, args);
        if (res.result != rtos::Result::full) break;
        (void)log_kick.release();
        (void)rtos::sleep_for(1u);
    }
    va_end(args);
    check(res.result == rtos::Result::ok, "log_printf enqueue");
    check(!res.truncated, "log_printf truncated");
    (void)log_kick.release();
}

void flush_logger() {
    for (unsigned i = 0u; i < 200u; ++i) {
        const auto li = logger.snapshot();
        if (li.queue.depth == 0u && !li.pending) break;
        (void)log_kick.release();
        (void)rtos::sleep_for(1u);
    }
    flush_uart();
}

void ext_irq_handler(void*) {
    const uint8_t pending = rtos_z80_in(kPortExtIrqPending);
    const uint8_t handled = static_cast<uint8_t>(pending & 0x07u);
    if (handled == 0u) return;
    rtos_z80_out(kPortExtIrqAck, handled);
    total_irqs = total_irqs + 1u;
    uint32_t bits = 0u;
    if ((handled & 0x01u) != 0u) bits |= kIrqSwBit;
    if ((handled & 0x02u) != 0u) bits |= kIrqRxBit;
    if ((handled & 0x04u) != 0u) bits |= kIrqBtnBit;
    (void)irq_events.set_from_isr(bits);
}

uint64_t read_raw_timer() {
    rtos_z80_out(0x20u, 0u);
    uint64_t value = 0u;
    auto* bytes = reinterpret_cast<uint8_t*>(&value);
    bytes[0] = rtos_z80_in(0x20u);
    bytes[1] = rtos_z80_in(0x21u);
    bytes[2] = rtos_z80_in(0x22u);
    bytes[3] = rtos_z80_in(0x23u);
    bytes[4] = rtos_z80_in(0x24u);
    bytes[5] = rtos_z80_in(0x25u);
    bytes[6] = rtos_z80_in(0x26u);
    bytes[7] = rtos_z80_in(0x27u);
    return value;
}

void wait_sem(rtos::Semaphore& sem, const char* what) {
    for (;;) {
        const auto res = sem.acquire(1000u);
        if (res == rtos::Result::ok) return;
        check(res == rtos::Result::timeout, what);
    }
}

uint32_t hash_step(uint32_t h, uint32_t seq, uint16_t prod) {
    return h * 1664525u + 1013904223u + seq + prod;
}

void low_worker(void*) {
    for (;;) {
        wait_sem(pi_low_go, "low go");
        check(pi_mutex.lock(200u) == rtos::Result::ok, "low lock");
        check(phase.set(kPhasePiLocked) == rtos::Result::ok, "low locked");
        // Hold briefly so high_worker (prio 4) blocks and donates priority over hog (prio 2).
        bool donated = false;
        for (unsigned i = 0u; i < 60u; ++i) {
            const auto info = rtos::snapshot(rows, kTotalThreads);
            for (size_t j = 0u; j < info.written_threads; ++j) {
                if (rows[j].current && rows[j].priority == 1u && rows[j].effective_priority == 4u) {
                    donated = true;
                }
            }
            if (donated) break;
            (void)rtos::sleep_for(1u);
        }
        pi_donated = donated ? 1u : 0u;
        check(pi_mutex.unlock() == rtos::Result::ok, "low unlock");
        check(phase.set(kPhasePiLowDone) == rtos::Result::ok, "low done");
    }
}

void high_worker(void*) {
    for (;;) {
        wait_sem(pi_high_go, "high go");
        check(pi_mutex.lock(200u) == rtos::Result::ok, "high lock");
        const uint32_t lat = static_cast<uint32_t>(read_raw_timer()) - pi_req_ts;
        pi_lat_last = lat;
        if (lat < pi_lat_min) pi_lat_min = lat;
        if (lat > pi_lat_max) pi_lat_max = lat;
        check(pi_mutex.unlock() == rtos::Result::ok, "high unlock");
        check(phase.set(kPhasePiHighDone) == rtos::Result::ok, "high done");
    }
}

void cpu_hog(void*) {
    for (;;) {
        wait_sem(hog_go, "hog go");
        uint32_t acc = 0xCAFEBABEu + run_count;
        uint32_t iters = 0u;
        while (!stop_hog.load()) {
            for (unsigned i = 0u; i < 32u; ++i) {
                acc = acc * 1664525u + 1013904223u;
            }
            hog_acc = acc;
            ++iters;
        }
        hog_iters.store(iters);
        check(phase.set(kPhaseHogDone) == rtos::Result::ok, "hog done");
    }
}

void producer(void* tag) {
    const auto id = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(tag));
    rtos::Semaphore& go = (id == 0u) ? prod0_go : prod1_go;
    rtos::Semaphore& take = (id == 0u) ? ping : pong;
    rtos::Semaphore& give = (id == 0u) ? pong : ping;
    const uint32_t done_bit = (id == 0u) ? kPhaseProd0Done : kPhaseProd1Done;

    for (;;) {
        wait_sem(go, "prod go");
        uint32_t h = 0x13579BDFu + run_count * 17u + id;
        for (uint32_t seq = 1u; seq <= kFifoPerProd; ++seq) {
            h = hash_step(h, seq, id);
            {
                rtos::LockGuard guard(stats_mutex, 200u);
                check(guard.owns_lock(), "prod mutex");
                fifo_produced = fifo_produced + 1u;
            }
            check(fifo.send({id, static_cast<uint16_t>(seq), h}, 200u) == rtos::Result::ok, "fifo send");
            if ((seq & 7u) == 0u) rtos::yield();
        }
        for (uint32_t i = 0u; i < kTokenRounds; ++i) {
            check(take.acquire(200u) == rtos::Result::ok, "token take");
            check(give.release() == rtos::Result::ok, "token give");
        }
        // Concurrent worker logging; tolerate queue-full backpressure.
        const auto lr = logger.printf("P%u#%lu m=%lu t=%lu\r\n",
                                      static_cast<unsigned int>(id),
                                      static_cast<unsigned long>(run_count),
                                      static_cast<unsigned long>(kFifoPerProd),
                                      static_cast<unsigned long>(kTokenRounds));
        check(lr.result != rtos::Result::invalid, "prod log invalid");
        if (lr.result == rtos::Result::ok) (void)log_kick.release();
        check(phase.set(done_bit) == rtos::Result::ok, "prod done");
    }
}

void consumer(void*) {
    for (;;) {
        wait_sem(cons_go, "cons go");
        uint32_t note = 0u;
        const uint32_t expected_note = 0x5A00u | (run_count & 0xFFu);
        check(rtos::wait_notification(note, 200u) == rtos::Result::ok && note == expected_note,
              "direct notify");
        uint16_t seq[2]{};
        uint32_t vals[2]{0x13579BDFu + run_count * 17u, 0x13579BDFu + run_count * 17u + 1u};
        for (uint32_t i = 0u; i < kFifoPerProd * 2u; ++i) {
            Item item{};
            check(fifo.receive(item, 200u) == rtos::Result::ok, "fifo recv");
            check(item.prod < 2u, "fifo prod");
            const auto id = item.prod;
            check(item.seq == ++seq[id], "fifo seq");
            vals[id] = hash_step(vals[id], item.seq, id);
            check(item.hash == vals[id], "fifo hash");
            {
                rtos::LockGuard guard(stats_mutex, 200u);
                check(guard.owns_lock(), "cons mutex");
                fifo_consumed = fifo_consumed + 1u;
            }
            if ((i & 7u) == 0u) rtos::yield();
        }
        check(seq[0] == kFifoPerProd && seq[1] == kFifoPerProd, "fifo count");
        check(phase.set(kPhaseConsDone) == rtos::Result::ok, "cons done");
    }
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, kTotalThreads);
    check(info.required_threads == kTotalThreads && info.written_threads == kTotalThreads,
          "snapshot count");
    const auto li = logger.snapshot();
    log_printf("SNAP tk=%lu cyc=%lu runs=%lu msg=%lu tok=%lu\r\n",
               static_cast<unsigned long>(info.ticks),
               static_cast<unsigned long>(static_cast<uint32_t>(info.elapsed_cycles)),
               static_cast<unsigned long>(run_count),
               static_cast<unsigned long>(total_msgs),
               static_cast<unsigned long>(total_tokens));
    log_printf("  log ok=%lu drop=%lu tx=%luB irq=%lu pi=%lu..%luc\r\n",
               static_cast<unsigned long>(li.sent),
               static_cast<unsigned long>(li.dropped),
               static_cast<unsigned long>(uart_tx_bytes),
               static_cast<unsigned long>(total_irqs),
               static_cast<unsigned long>(pi_lat_min),
               static_cast<unsigned long>(pi_lat_max));
    for (size_t i = 0u; i < info.written_threads; ++i) {
        check(rows[i].guard_ok, "stack guard corrupted");
        check(rows[i].dispatches > 0u, "missing dispatches");
        size_t cap = kWorkerStackBytes;
        if (rows[i].id == &threads[0]) {
            cap = kCoordStackBytes;
        } else if (rows[i].id == &threads[5] || rows[i].id == &threads[6]) {
            cap = kProdStackBytes;
        }
        rtos::StackUsage usage{};
        check(rtos::stack_usage(*rows[i].id, usage, cap), "stack_usage");
        log_printf("  %s p=%u e=%u d=%lu stk=%u/%u\r\n",
                   rows[i].name ? rows[i].name : "?",
                   static_cast<unsigned int>(rows[i].priority),
                   static_cast<unsigned int>(rows[i].effective_priority),
                   static_cast<unsigned long>(static_cast<uint32_t>(rows[i].dispatches)),
                   static_cast<unsigned int>(usage.used_bytes),
                   static_cast<unsigned int>(usage.capacity_bytes));
    }
}

void run_suite(bool verbose, bool rerun) {
    const uint64_t t_start = read_raw_timer();
    run_count = run_count + 1u;

    if (verbose) {
        log_printf(rerun ? "\r\nRe-running Tang 20K Z80 stress suite...\r\n"
                         : "\r\nNexRT Z80 SoC on Sipeed Tang 20K\r\n");
        log_printf("Board ID=0x%X clk=%luHz threads=%u\r\n",
                   static_cast<unsigned int>(rtos_z80_in(kPortStatus)),
                   static_cast<unsigned long>(kTimerHz),
                   static_cast<unsigned int>(kTotalThreads));
    }

    // 1) .data ROM->RAM copy (first boot) and ROM write protection.
    if (!rerun && run_count == 1u) {
        check(data_canary == kDataMagic, ".data copy mismatch");
        data_canary = kDataMutated;
        check(data_canary == kDataMutated, "RAM readback");
        data_canary = kDataMagic;
    }
    auto* rom0 = reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(0x0000u));
    const uint8_t orig = *rom0;
    *rom0 = static_cast<uint8_t>(~orig);
    check(*rom0 == orig, "ROM write protection");
    if (verbose) log_printf("PASS: .data copy & ROM write-protect\r\n");

    // 2) External IRQ line 0 software-pend + ISR acknowledge.
    uint32_t bits = 0u;
    (void)irq_events.clear(kIrqSwBit);
    rtos_z80_out(kPortExtIrqPending, 0x01u);
    check(irq_events.wait_any(kIrqSwBit, bits, 50u) == rtos::Result::ok, "ext irq line 0");
    if (verbose) log_printf("PASS: ext IRQ line 0\r\n");

    // 3) Callee-saved IX and live asynchronous IRQ register/shadow canaries (pos + neg).
    check(rtos_z80_callee_canary(0u) == 1u, "callee canary");
    check(rtos_z80_callee_canary(1u) == 0u, "callee canary neg");
    check(rtos_z80_irq_canary(1u) == 0u, "irq canary neg D");
    check(rtos_z80_irq_canary(2u) == 0u, "irq canary neg F");
    check(rtos_z80_irq_canary(3u) == 0u, "irq canary neg HL'");
    check(rtos_z80_irq_canary(0u) == 1u, "irq canary");
    if (verbose) log_printf("PASS: register & shadow canaries (pos+neg)\r\n");

    // 4) PreemptLock and AtomicU32 checks.
    {
        rtos::PreemptLock plock;
        check(plock.acquired(), "PreemptLock acquire");
        check(!rtos::sleep_for(1u), "sleep under PreemptLock");
    }
    atomic_ops.store(0u);
    uint32_t expected = 0u;
    check(atomic_ops.compare_exchange(expected, 10u) && atomic_ops.fetch_add(5u) == 10u &&
              atomic_ops.load() == 15u,
          "AtomicU32 ops");
    if (verbose) log_printf("PASS: PreemptLock & AtomicU32\r\n");

    // 5) Priority inheritance under active medium-priority CPU hog.
    pi_donated = 0u;
    stop_hog.store(0u);
    hog_iters.store(0u);
    (void)phase.clear(kAllPhaseBits);
    check(pi_low_go.release() == rtos::Result::ok, "release low");
    check(phase.wait_any(kPhasePiLocked, bits, 100u) == rtos::Result::ok, "wait low lock");
    check(hog_go.release() == rtos::Result::ok, "release hog");
    pi_req_ts = static_cast<uint32_t>(read_raw_timer());
    check(pi_high_go.release() == rtos::Result::ok, "release high");
    // Do NOT wait for kPhasePiLowDone yet: low (prio 1) is preempted by hog (prio 2) until hog stops.
    check(phase.wait_any(kPhasePiHighDone, bits, 200u) == rtos::Result::ok, "wait high done");
    check(pi_donated == 1u, "priority inheritance");
    if (verbose) {
        log_printf("PASS: priority inheritance under hog lat=%luc\r\n",
                   static_cast<unsigned long>(pi_lat_last));
    }

    // 6) Contended 2-producer FIFO + mutex + semaphore ping-pong + notify + worker logging.
    fifo_produced = 0u;
    fifo_consumed = 0u;
    check(cons_go.release() == rtos::Result::ok, "release cons");
    check(prod0_go.release() == rtos::Result::ok, "release prod0");
    check(prod1_go.release() == rtos::Result::ok, "release prod1");
    check(rtos::notify(threads[7], 0x5A00u | (run_count & 0xFFu), rtos::NotifyAction::overwrite) ==
              rtos::Result::ok,
          "notify cons");
    const uint32_t ipc_mask = kPhaseProd0Done | kPhaseProd1Done | kPhaseConsDone;
    check(phase.wait_all(ipc_mask, bits, 400u) == rtos::Result::ok, "wait ipc");
    stop_hog.store(1u);
    check(phase.wait_any(kPhaseHogDone, bits, 200u) == rtos::Result::ok, "wait hog done");
    check(phase.wait_any(kPhasePiLowDone, bits, 200u) == rtos::Result::ok, "wait low done");
    const uint32_t iters = hog_iters.load();
    check(fifo_produced == kFifoPerProd * 2u && fifo_consumed == kFifoPerProd * 2u, "fifo counts");
    check(iters > 0u, "hog starved");
    total_msgs = total_msgs + kFifoPerProd * 2u;
    total_tokens = total_tokens + kTokenRounds;
    if (verbose) {
        log_printf("PASS: 2P1C FIFO (%lu) + tokens (%lu) + hog (%lu)\r\n",
                   static_cast<unsigned long>(kFifoPerProd * 2u),
                   static_cast<unsigned long>(kTokenRounds),
                   static_cast<unsigned long>(iters));
    }

    // 7) 64-bit hardware timer monotonicity and logger integrity.
    const uint64_t t_end = read_raw_timer();
    check(t_end > t_start, "timer monotonicity");
    const uint32_t dt_ms = static_cast<uint32_t>((t_end - t_start) / kCyclesPerMs);
    const auto li = logger.snapshot();
    check(li.errors == 0u && li.truncated == 0u, "logger error");
    if (verbose) log_printf("PASS: 64-bit timer monotonic dt=%lums\r\n", static_cast<unsigned long>(dt_ms));

    // 8) Snapshot, stack guards, and watermarks across all 9 threads.
    if (verbose) {
        print_snapshot();
        log_printf(rerun ? "TANG20K_Z80_RERUN_PASS\r\n" : "TANG20K_Z80_PASS\r\n");
    } else {
        const auto info = rtos::snapshot(rows, kTotalThreads);
        check(info.required_threads == kTotalThreads && info.written_threads == kTotalThreads,
              "soak snapshot count");
        for (size_t i = 0u; i < info.written_threads; ++i) {
            check(rows[i].guard_ok, "stack guard corrupted");
            check(rows[i].dispatches > 0u, "missing dispatches");
        }
        log_printf("[SOAK #%lu] PASS dt=%lums tk=%lu msg=%lu hog=%lu\r\n",
                   static_cast<unsigned long>(run_count),
                   static_cast<unsigned long>(dt_ms),
                   static_cast<unsigned long>(info.ticks),
                   static_cast<unsigned long>(total_msgs),
                   static_cast<unsigned long>(iters));
        log_printf("  pi=%lu..%luc irq=%lu log=%lu/%lu\r\n",
                   static_cast<unsigned long>(pi_lat_min),
                   static_cast<unsigned long>(pi_lat_max),
                   static_cast<unsigned long>(total_irqs),
                   static_cast<unsigned long>(li.sent),
                   static_cast<unsigned long>(li.dropped));
        if ((run_count % 5u) == 0u) print_snapshot();
    }

    flush_logger();
    rtos_z80_out(kPortStatus, 0u);
}

void print_help() {
    log_printf("Cmd: [p] pause/soak [r] rerun [s] snap [l] LED [h/?] help\r\n");
}

void coordinator(void*) {
    // Enable external IRQ lines 0 (SW test), 1 (UART RX), and 2 (user button).
    rtos_z80_out(kPortExtIrqEnable, 0x07u);

    run_suite(true, false);
    print_help();
    flush_logger();

    for (;;) {
        uint32_t bits = 0u;
        const auto res = irq_events.wait_any(kIrqRxBit | kIrqBtnBit, bits, soak_enabled ? 100u : 20u);

        bool saw_rx = false;
        while ((rtos_z80_in(kPortUartStatus) & 0x04u) != 0u) {
            saw_rx = true;
            const char ch = static_cast<char>(rtos_z80_in(kPortUartData));
            if (ch == 'p' || ch == 'P') {
                soak_enabled = !soak_enabled;
                log_printf(soak_enabled ? "SOAK=RUNNING\r\n" : "SOAK=PAUSED\r\n");
            } else if (ch == 'r' || ch == 'R') {
                run_suite(true, true);
            } else if (ch == 's' || ch == 'S') {
                print_snapshot();
            } else if (ch == 'l' || ch == 'L') {
                led_state = static_cast<uint8_t>((led_state ^ 0x01u) & 0x0Fu);
                rtos_z80_out(kPortLedUser, led_state);
                log_printf("LED=%u\r\n", static_cast<unsigned int>(led_state));
            } else if (ch == 'h' || ch == 'H' || ch == '?') {
                print_help();
            }
        }
        if (saw_rx) flush_logger();

        if ((bits & kIrqBtnBit) != 0u) {
            log_printf("User button pressed\r\n");
            run_suite(true, true);
        }

        if (res == rtos::Result::timeout && !saw_rx && (bits & kIrqBtnBit) == 0u && soak_enabled) {
            run_suite(false, false);
        }
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::register_external_irq(0u, ext_irq_handler, nullptr)) return 1;
    if (!rtos::create(threads[0], coordinator, nullptr, 5u, coord_stack, "coord")) return 1;
    if (!rtos::create(threads[1], uart_drain_worker, nullptr, 6u, worker_stacks[0], "uart")) return 1;
    if (!rtos::create(threads[2], low_worker, nullptr, 1u, worker_stacks[1], "low")) return 1;
    if (!rtos::create(threads[3], high_worker, nullptr, 4u, worker_stacks[2], "high")) return 1;
    if (!rtos::create(threads[4], cpu_hog, nullptr, 2u, worker_stacks[3], "hog")) return 1;
    if (!rtos::create(threads[5], producer, reinterpret_cast<void*>(0u), 2u, prod_stacks[0], "prod0")) return 1;
    if (!rtos::create(threads[6], producer, reinterpret_cast<void*>(1u), 2u, prod_stacks[1], "prod1")) return 1;
    if (!rtos::create(threads[7], consumer, nullptr, 2u, worker_stacks[4], "cons")) return 1;
    rtos::start(kTimerHz);
}
