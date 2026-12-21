/** @file
 * @brief Interactive hardware bench test suite for the Tang Nano 20K Z80 SoC.
 *
 * Runs strictly with boot-static storage inside 48 KiB ROM + 16 KiB RAM over
 * the onboard 115200 8N1 USB-UART (ports 0x00/0x02). Verifies .data ROM->RAM
 * copy, ROM write protection, external IRQ controller fan-in (software pend,
 * UART RX, and S2 button), callee and live IRQ register/shadow canaries,
 * priority inheritance, FIFO IPC, 64-bit timer monotonicity, and stack guards,
 * then offers an interactive serial/button bench console.
 */
#include "rtos_ipc.hpp"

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

constexpr uint32_t kPhasePiStart = 1u;
constexpr uint32_t kPhasePiLocked = 2u;
constexpr uint32_t kPhasePiDone = 4u;
constexpr uint32_t kPhaseFifoStart = 8u;
constexpr uint32_t kPhaseFifoProdDone = 16u;
constexpr uint32_t kPhaseFifoConsDone = 32u;

constexpr uint32_t kFifoRounds = 32u;
constexpr uint32_t kDataMagic = 0xA55A1234u;
constexpr uint32_t kDataMutated = 0x5AA54321u;

// Initialized .data global proving start.S copied LMA (ROM) -> VMA (RAM).
static volatile uint32_t data_canary = kDataMagic;

static rtos::Thread threads[5];
static rtos::Stack<512> stacks[5];
static rtos::ThreadInfo rows[6];

struct Item {
    uint16_t seq;
    uint16_t tag;
    uint32_t hash;
};

static rtos::Queue<Item, 4> fifo;
static rtos::Mutex pi_mutex;
static rtos::Semaphore pi_low_go(0u, 1u);
static rtos::Semaphore pi_high_go(0u, 1u);
static rtos::Semaphore fifo_prod_go(0u, 1u);
static rtos::Semaphore fifo_cons_go(0u, 1u);
static rtos::EventFlags phase;
static rtos::EventFlags irq_events;

static volatile uint32_t pi_donated{};
static volatile uint32_t fifo_produced{};
static volatile uint32_t fifo_consumed{};
static volatile uint32_t run_count{};
static uint8_t led_state{};

void put_char(char ch) {
    while ((rtos_z80_in(kPortUartStatus) & 0x01u) == 0u) {}
    rtos_z80_out(kPortUartData, static_cast<uint8_t>(ch));
}

void put_str(const char* text) {
    while (*text) {
        const char ch = *text++;
        if (ch == '\n') put_char('\r');
        put_char(ch);
    }
}

void flush_uart() {
    while ((rtos_z80_in(kPortUartStatus) & 0x02u) == 0u) {}
}

void put_u32(uint32_t value) {
    char buf[12]{};
    unsigned at = 10u;
    do {
        buf[--at] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    put_str(buf + at);
}

void put_hex8(uint8_t value) {
    static const char hex[] = "0123456789ABCDEF";
    put_char(hex[(value >> 4) & 0x0Fu]);
    put_char(hex[value & 0x0Fu]);
}

[[noreturn]] void fail(const char* message) {
    put_str("FAIL: ");
    put_str(message);
    put_str("\n");
    flush_uart();
    rtos_z80_out(kPortStatus, 1u);
    for (;;) asm volatile("halt" ::: "memory");
}

void check(bool condition, const char* message) {
    if (!condition) fail(message);
}

void ext_irq_handler(void*) {
    const uint8_t pending = rtos_z80_in(kPortExtIrqPending);
    const uint8_t handled = static_cast<uint8_t>(pending & 0x07u);
    if (handled == 0u) return;
    rtos_z80_out(kPortExtIrqAck, handled);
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

void low_worker(void*) {
    for (;;) {
        wait_sem(pi_low_go, "low go");
        check(pi_mutex.lock(100u) == rtos::Result::ok, "low lock");
        check(phase.set(kPhasePiLocked) == rtos::Result::ok, "low locked");
        // Wait briefly for high_worker to block and donate priority 4.
        bool donated = false;
        for (unsigned i = 0; i < 40u; ++i) {
            const auto info = rtos::snapshot(rows, 6u);
            for (size_t j = 0; j < info.written_threads; ++j) {
                if (rows[j].current && rows[j].priority == 1u && rows[j].effective_priority == 4u) {
                    donated = true;
                }
            }
            if (donated) break;
            (void)rtos::sleep_for(1u);
        }
        pi_donated = donated ? 1u : 0u;
        check(pi_mutex.unlock() == rtos::Result::ok, "low unlock");
        check(phase.set(kPhasePiStart) == rtos::Result::ok, "low done");
    }
}

void high_worker(void*) {
    for (;;) {
        wait_sem(pi_high_go, "high go");
        check(pi_mutex.lock(100u) == rtos::Result::ok, "high lock");
        check(pi_mutex.unlock() == rtos::Result::ok, "high unlock");
        check(phase.set(kPhasePiDone) == rtos::Result::ok, "high done");
    }
}

void producer(void*) {
    for (;;) {
        wait_sem(fifo_prod_go, "prod go");
        uint32_t h = 0x13579BDFu + run_count;
        for (uint32_t seq = 1u; seq <= kFifoRounds; ++seq) {
            h = h * 1664525u + 1013904223u + seq;
            check(fifo.send({static_cast<uint16_t>(seq), 0xBEEFu, h}, 100u) == rtos::Result::ok, "fifo send");
            fifo_produced = fifo_produced + 1u;
            if ((seq & 7u) == 0u) rtos::yield();
        }
        check(phase.set(kPhaseFifoProdDone) == rtos::Result::ok, "prod done");
    }
}

void consumer(void*) {
    for (;;) {
        wait_sem(fifo_cons_go, "cons go");
        uint32_t expected_h = 0x13579BDFu + run_count;
        for (uint32_t seq = 1u; seq <= kFifoRounds; ++seq) {
            expected_h = expected_h * 1664525u + 1013904223u + seq;
            Item item{};
            check(fifo.receive(item, 100u) == rtos::Result::ok, "fifo recv");
            check(item.seq == static_cast<uint16_t>(seq), "fifo seq");
            check(item.tag == 0xBEEFu, "fifo tag");
            check(item.hash == expected_h, "fifo hash");
            fifo_consumed = fifo_consumed + 1u;
            if ((seq & 7u) == 0u) rtos::yield();
        }
        check(phase.set(kPhaseFifoConsDone) == rtos::Result::ok, "cons done");
    }
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, 6u);
    check(info.required_threads == 6u && info.written_threads == 6u, "snapshot count");
    put_str("SNAP ticks=");
    put_u32(info.ticks);
    put_str(" cycles=");
    put_u32(static_cast<uint32_t>(info.elapsed_cycles));
    put_str(" runs=");
    put_u32(run_count);
    put_str("\n");
    for (size_t i = 0; i < info.written_threads; ++i) {
        check(rows[i].guard_ok, "stack guard corrupted");
        check(rows[i].dispatches > 0u, "missing dispatches");
        rtos::StackUsage usage{};
        check(rtos::stack_usage(*rows[i].id, usage, 512u), "stack_usage");
        put_str("  ");
        put_str(rows[i].name ? rows[i].name : "?");
        put_str(" p=");
        put_u32(rows[i].priority);
        put_str(" eff=");
        put_u32(rows[i].effective_priority);
        put_str(" d=");
        put_u32(static_cast<uint32_t>(rows[i].dispatches));
        put_str(" stk=");
        put_u32(usage.used_bytes);
        put_str("/");
        put_u32(usage.capacity_bytes);
        put_str("\n");
    }
}

void run_suite(bool rerun) {
    run_count = run_count + 1u;
    put_str(rerun ? "\nRe-running Tang Nano 20K Z80 suite...\n"
                  : "\nNexRT Z80 SoC on Sipeed Tang Nano 20K\n");
    put_str("Board ID=0x");
    put_hex8(rtos_z80_in(kPortStatus));
    put_str(" clk=");
    put_u32(kTimerHz);
    put_str("Hz\n");

    // 1) .data ROM->RAM copy (first boot) and ROM write protection.
    if (!rerun) {
        check(data_canary == kDataMagic, ".data copy mismatch");
        data_canary = kDataMutated;
        check(data_canary == kDataMutated, "RAM readback");
        data_canary = kDataMagic;
    }
    auto* rom0 = reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(0x0000u));
    const uint8_t orig = *rom0;
    *rom0 = static_cast<uint8_t>(~orig);
    check(*rom0 == orig, "ROM write protection");
    put_str("PASS: .data copy & ROM write-protect\n");

    // 2) External IRQ line 0 software-pend + ISR acknowledge.
    uint32_t bits = 0u;
    (void)irq_events.clear(kIrqSwBit);
    rtos_z80_out(kPortExtIrqPending, 0x01u);
    check(irq_events.wait_any(kIrqSwBit, bits, 50u) == rtos::Result::ok, "ext irq line 0");
    put_str("PASS: ext IRQ line 0\n");

    // 3) Callee-saved and live asynchronous IRQ register/shadow canaries.
    check(rtos_z80_callee_canary(0u) == 1u, "callee canary");
    check(rtos_z80_callee_canary(1u) == 0u, "callee canary neg");
    check(rtos_z80_irq_canary(0u) == 1u, "irq canary");
    put_str("PASS: register & shadow canaries\n");

    // 4) Priority inheritance check.
    pi_donated = 0u;
    (void)phase.clear(kPhasePiStart | kPhasePiLocked | kPhasePiDone);
    check(pi_low_go.release() == rtos::Result::ok, "release low");
    check(phase.wait_any(kPhasePiLocked, bits, 100u) == rtos::Result::ok, "wait low lock");
    check(pi_high_go.release() == rtos::Result::ok, "release high");
    check(phase.wait_any(kPhasePiDone, bits, 200u) == rtos::Result::ok, "wait high done");
    check(phase.wait_any(kPhasePiStart, bits, 200u) == rtos::Result::ok, "wait low done");
    check(pi_donated == 1u, "priority inheritance");
    put_str("PASS: priority inheritance\n");

    // 5) 32-round producer/consumer FIFO check.
    fifo_produced = 0u;
    fifo_consumed = 0u;
    (void)phase.clear(kPhaseFifoStart | kPhaseFifoProdDone | kPhaseFifoConsDone);
    check(fifo_cons_go.release() == rtos::Result::ok, "release cons");
    check(fifo_prod_go.release() == rtos::Result::ok, "release prod");
    check(phase.wait_any(kPhaseFifoProdDone, bits, 300u) == rtos::Result::ok, "wait prod");
    check(phase.wait_any(kPhaseFifoConsDone, bits, 300u) == rtos::Result::ok, "wait cons");
    check(fifo_produced == kFifoRounds && fifo_consumed == kFifoRounds, "fifo counts");
    put_str("PASS: FIFO IPC 32 rounds\n");

    // 6) 64-bit hardware timer monotonicity.
    const uint64_t t0 = read_raw_timer();
    (void)rtos::sleep_for(1u);
    const uint64_t t1 = read_raw_timer();
    check(t1 > t0, "timer monotonicity");
    put_str("PASS: 64-bit timer monotonic\n");

    // 7) Snapshot, guards, and stack watermarks.
    print_snapshot();

    put_str(rerun ? "TANG20K_Z80_RERUN_PASS\n" : "TANG20K_Z80_PASS\n");
    flush_uart();
    rtos_z80_out(kPortStatus, 0u);
}

void print_help() {
    put_str("Commands: [r] rerun  [s] snapshot  [l] toggle LED  [h/?] help\n");
}

void coordinator(void*) {
    // Enable external IRQ lines 0 (SW test), 1 (UART RX), and 2 (S2 button).
    rtos_z80_out(kPortExtIrqEnable, 0x07u);

    run_suite(false);
    print_help();

    for (;;) {
        uint32_t bits = 0u;
        (void)irq_events.wait_any(kIrqRxBit | kIrqBtnBit, bits, 10u);

        if ((bits & kIrqBtnBit) != 0u) {
            put_str("Button S2 pressed\n");
            run_suite(true);
        }

        while ((rtos_z80_in(kPortUartStatus) & 0x04u) != 0u) {
            const char ch = static_cast<char>(rtos_z80_in(kPortUartData));
            if (ch == 'r' || ch == 'R') {
                run_suite(true);
            } else if (ch == 's' || ch == 'S') {
                print_snapshot();
            } else if (ch == 'l' || ch == 'L') {
                led_state = static_cast<uint8_t>((led_state ^ 0x01u) & 0x0Fu);
                rtos_z80_out(kPortLedUser, led_state);
                put_str("LED=");
                put_u32(led_state);
                put_str("\n");
            } else if (ch == 'h' || ch == 'H' || ch == '?') {
                print_help();
            }
        }
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::register_external_irq(0u, ext_irq_handler, nullptr)) return 1;
    if (!rtos::create(threads[0], coordinator, nullptr, 5u, stacks[0], "coord")) return 1;
    if (!rtos::create(threads[1], low_worker, nullptr, 1u, stacks[1], "low")) return 1;
    if (!rtos::create(threads[2], high_worker, nullptr, 4u, stacks[2], "high")) return 1;
    if (!rtos::create(threads[3], producer, nullptr, 2u, stacks[3], "prod")) return 1;
    if (!rtos::create(threads[4], consumer, nullptr, 2u, stacks[4], "cons")) return 1;
    rtos::start(kTimerHz);
}
