/** @file
 * @brief NXP i.MX RT1180 Cortex-M33 (300 MHz) boot / NETC TSN / EtherCAT / AMP supervisor.
 */
#include "rtos_ipc.hpp"
#include "rtos_amp.hpp"
#include "rtos_ethernet.hpp"
#include "rtos_web.hpp"
#include "rtos_trace.hpp"
#include "imxrt1180_hw.hpp"
#include "imxrt1180_regs.hpp"
#include "net_stack.hpp"

extern "C" uint32_t rtos_arm_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_arm_irq_canary(uint32_t inject);
extern "C" void rtos_arm_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

struct AmpMsg { uint32_t seq{}, cmd{}, ticks{}; };
__attribute__((section(".amp_shared"))) static rtos::amp::AmpChannel<AmpMsg, 8> amp_to_m7;
struct LoopMacState { uint8_t rx_frame[64]{}; size_t rx_len{}; uint32_t tx_count{}; };

static rtos::Logger<12, 80> logger;
static rtos::Thread sup_thread, net_thread;
static rtos::Stack<2048> sup_stack, net_stack_stk;
static rtos::ThreadInfo rows[4];
static rtos::trace::TraceRing<64> trace_ring;
static pico2w::NetStack net;
static LoopMacState loop_mac;
static volatile uint32_t test_mask{};

int sink(void*, const char* d, size_t n) { imxrt1180::console_write(d, n); return static_cast<int>(n); }
void flush_logs() { while (logger.drain(sink, nullptr, 128u) != rtos::Result::empty) {} }
bool mac_up(void*) { return true; }
rtos::net::Io mac_rx(void* ctx, uint8_t* f, size_t cap, size_t* len) {
    auto* m = static_cast<LoopMacState*>(ctx);
    if (m->rx_len == 0u || m->rx_len > cap) return rtos::net::Io::empty;
    for (size_t i = 0; i < m->rx_len; ++i) f[i] = m->rx_frame[i];
    if (len) *len = m->rx_len;
    m->rx_len = 0u;
    return rtos::net::Io::ok;
}
rtos::net::Io mac_tx(void* ctx, const uint8_t*, size_t) {
    auto* m = static_cast<LoopMacState*>(ctx);
    m->tx_count = m->tx_count + 1u;
    return rtos::net::Io::ok;
}

void net_worker(void*) {
    rtos::net::Mac mac{};
    mac.context = &loop_mac; mac.receive = &mac_rx; mac.transmit = &mac_tx; mac.link_up = &mac_up;
    pico2w::NetStack::Config cfg{};
    cfg.mac[0] = 0x02u; cfg.mac[1] = 0x11u; cfg.mac[5] = 0x80u;
    cfg.ip = {192, 168, 4, 1}; cfg.netmask = {255, 255, 255, 0}; cfg.gateway = {192, 168, 4, 1};
    (void)net.initialize(mac, cfg);
    for (;;) { net.poll(imxrt1180::time_ms_32()); (void)rtos::sleep_for(10u); }
}

void supervisor(void*) {
    uint32_t m = 0u;
    if (rtos_arm_callee_canary(0u) == 1u && rtos_arm_callee_canary(1u) == 0u &&
        rtos_arm_irq_canary(0u) == 1u && rtos_arm_irq_canary(1u) == 0u) m |= 1u;
    const auto info = imxrt1180::industrial_net_info();
    if (amp_to_m7.send({1u, 0xEC47u, rtos::ticks()})) {
        imxrt1180::mu_ring_peer(1u);
        m |= 2u;
    }
    trace_ring.record(imxrt1180::time_us_64(), rtos::trace::ev_boot, 0u, m);
    test_mask = m;
    (void)logger.printf("\nNexRT i.MX RT1180 CM33 @ 300 MHz NETC=0x%lX ECAT=0x%lX AMP=0x%lX mask=0x%lX\n",
                        static_cast<unsigned long>(info.enetc_psi0_base),
                        static_cast<unsigned long>(info.ecat_base),
                        static_cast<unsigned long>(info.ocram2_amp_base),
                        static_cast<unsigned long>(test_mask));
    flush_logs();
    for (;;) {
        const auto s = rtos::snapshot(rows, 4u);
        (void)logger.printf("CM33 tk=%lu thr=%u arp=%lu\n",
                            static_cast<unsigned long>(s.ticks),
                            static_cast<unsigned>(s.written_threads),
                            static_cast<unsigned long>(net.stats().arp_replies));
        flush_logs();
        (void)rtos::sleep_for(2000u);
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(sup_thread, supervisor, nullptr, 4u, sup_stack, "sup")) return 1;
    if (!rtos::create(net_thread, net_worker, nullptr, 3u, net_stack_stk, "netc")) return 1;
    rtos::start(imxrt1180::kGpt1Hz, 1000u);
}
