/** @file
 * @brief NXP i.MX RT1180 Cortex-M7 (800 MHz) deterministic real-time peer core.
 */
#include "rtos_ipc.hpp"
#include "rtos_amp.hpp"
#include "rtos_rm.hpp"
#include "rtos_trace.hpp"
#include "imxrt1180_hw.hpp"
#include "imxrt1180_regs.hpp"

extern "C" uint32_t rtos_arm_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_arm_irq_canary(uint32_t inject);
extern "C" void rtos_arm_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

struct AmpMsg { uint32_t seq{}, cmd{}, ticks{}; };
__attribute__((section(".amp_shared"))) static rtos::amp::AmpChannel<AmpMsg, 8> amp_from_m33;

static rtos::Logger<8, 80> logger;
static rtos::Thread ctrl_thread;
static rtos::Stack<2048> ctrl_stack;
static rtos::RateMonotonicPeriod rm_period;
static rtos::trace::TraceRing<64> trace_ring;
static rtos::ThreadInfo rows[3];

int sink(void*, const char* d, size_t n) { imxrt1180::console_write(d, n); return static_cast<int>(n); }
void flush_logs() { while (logger.drain(sink, nullptr, 128u) != rtos::Result::empty) {} }

void control_loop(void*) {
    const uint32_t can_ok = (rtos_arm_callee_canary(0u) == 1u && rtos_arm_callee_canary(1u) == 0u &&
                             rtos_arm_irq_canary(0u) == 1u && rtos_arm_irq_canary(1u) == 0u) ? 1u : 0u;
    (void)logger.printf("\nNexRT i.MX RT1180 CM7 @ 800 MHz AMP=0x%lX canaries=%lu\n",
                        static_cast<unsigned long>(imxrt1180::kOcram2AmpBase),
                        static_cast<unsigned long>(can_ok));
    flush_logs();
    uint32_t loops = 0u, amp_rx_cnt = 0u;
    for (;;) {
        uint32_t tok = 0u;
        if (imxrt1180::mu_poll_peer(tok)) {
            AmpMsg msg{};
            while (amp_from_m33.receive(msg)) ++amp_rx_cnt;
        }
        rtos::Tick sleep_tk = 0u;
        (void)rm_period.step(10u, rtos::ticks(), imxrt1180::time_us_64(), sleep_tk);
        if ((++loops % 200u) == 0u) {
            trace_ring.record(imxrt1180::time_us_64(), rtos::trace::ev_boot, 1u, loops);
            const auto s = rtos::snapshot(rows, 3u);
            (void)logger.printf("CM7 tk=%lu loops=%lu amp_rx=%lu\n",
                                static_cast<unsigned long>(s.ticks),
                                static_cast<unsigned long>(loops),
                                static_cast<unsigned long>(amp_rx_cnt));
            flush_logs();
        }
        (void)rtos::sleep_for(sleep_tk > 0u ? sleep_tk : 10u);
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(ctrl_thread, control_loop, nullptr, 5u, ctrl_stack, "ctrl")) return 1;
    rtos::start(imxrt1180::kGpt1Hz, 1000u);
}
