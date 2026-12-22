/** @file
 * @brief Minimal single-core NexRT baseline for ESP32-S3 (Xtensa LX7).
 *
 * Two static threads plus idle over UART0 and hardware USB-Serial-JTAG.
 * No BSP, OSI, sync, or optional services — baseline IRAM/DRAM reference.
 */
#include "rtos.hpp"
#include "esp32s3_hw.hpp"

namespace {

constexpr uint32_t kTimerHz = 16'000'000u; // ESP32-S3 SYSTIMER UNIT0 = 16 MHz.

static rtos::Thread worker_a, worker_b;
static rtos::Stack<2048> stack_a, stack_b;
static volatile uint32_t count_a{}, count_b{};

void put_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0u) buf[i++] = '0';
    while (v > 0u) { buf[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (i > 0) esp32s3::console_write_byte(static_cast<uint8_t>(buf[--i]));
}

void task_a(void*) {
    esp32s3::console_puts("\nNexRT esp32s3-nano (Xtensa LX7, 16 MHz SYSTIMER)\n");
    for (;;) {
        count_a = count_a + 1u;
        esp32s3::console_puts("heartbeat a="); put_u32(count_a);
        esp32s3::console_puts(" b="); put_u32(count_b);
        esp32s3::console_puts(" tk="); put_u32(rtos::ticks());
        esp32s3::console_puts("\n");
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
