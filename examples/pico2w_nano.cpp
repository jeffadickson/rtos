/** @file
 * @brief Minimal single-core NexRT baseline for Raspberry Pi Pico 2 W (RP2350).
 *
 * Two static threads plus idle over UART0 (115200 8N1, GPIO0/GPIO1). No Wi-Fi,
 * BLE, USB-CDC, sync, or optional services — baseline Flash/RAM reference.
 */
#include "rtos.hpp"
#include "rp2350_hw.hpp"

namespace {

constexpr uint32_t kTimerHz = 1'000'000u; // RP2350 TIMER0 = 1 MHz.

static rtos::Thread worker_a, worker_b;
static rtos::Stack<1024> stack_a, stack_b;
static volatile uint32_t count_a{}, count_b{};

void put_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0u) { buf[i++] = '0'; }
    while (v > 0u) { buf[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (i > 0) pico2w::uart0_write_byte(static_cast<uint8_t>(buf[--i]));
}

void task_a(void*) {
    pico2w::uart0_puts("\nNexRT pico2w-nano (RP2350 Cortex-M33, 150 MHz)\n");
    for (;;) {
        count_a = count_a + 1u;
        pico2w::uart0_puts("heartbeat a="); put_u32(count_a);
        pico2w::uart0_puts(" b="); put_u32(count_b);
        pico2w::uart0_puts(" tk="); put_u32(rtos::ticks());
        pico2w::uart0_puts("\n");
        (void)rtos::sleep_for(1000u);
    }
}

void task_b(void*) {
    for (;;) {
        count_b = count_b + 1u;
        (void)rtos::sleep_for(250u);
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(worker_a, task_a, nullptr, 2u, stack_a, "hb")) return 1;
    if (!rtos::create(worker_b, task_b, nullptr, 1u, stack_b, "cnt")) return 1;
    rtos::start(kTimerHz, 1000u);
}
