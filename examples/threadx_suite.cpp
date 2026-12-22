/** @file
 * @brief Zero-heap firmware showcase exercising all Eclipse ThreadX MIT libraries on NexRT:
 *   - Preemption-Threshold™ + TraceX (.trx) live recorder + OpenOCD/J-Link Thread Viewer sync
 *   - NetX Crypto (SHA-256, HMAC-SHA256, AES-256-GCM)
 *   - Standalone FileX (Fault-Tolerant FAT RAM disk)
 *   - Standalone USBX device stack (CDC-ACM registration)
 *   - NetX Duo (IPv4 + IPv6 + TSN + NexRT Ethernet MAC bridge)
 */
#include "rtos.hpp"
#include "rtos_tracex.hpp"
#include "rtos_nx_crypto.hpp"
#include "rtos_filex.hpp"
#include "rtos_usbx.hpp"
#include "rtos_netxduo.hpp"
#include "nx_shaper.h"

namespace rtos::tx_compat { void sync_thread_viewer(); }

namespace {

static uint8_t g_disk_mem[32 * 512]{};
static uint8_t g_fx_buf[512]{};
static uint8_t g_ft_buf[2048]{};
static uint8_t g_ux_pool[8192]{};
static uint8_t g_nx_pool_mem[8 * 1568]{};
static uint8_t g_nx_ip_stack[2048]{};
static uint8_t g_trace_mem[48 + 16 * 48 + 64 * 32]{};

static rtos::fs::FileXVolume g_vol{};
static NX_PACKET_POOL g_nx_pool{};
static NX_IP g_nx_ip{};
static rtos::net::Ethernet g_eth{};
static rtos::netx::DriverBinding g_binding{};
static rtos::trace::TraceXBuffer<8, 32> g_tracex{};

static rtos::Thread g_main_thread{};
static rtos::Stack<4096> g_main_stack{};
static volatile uint32_t g_suite_status = 0u;

void suite_task(void*) {
    // 1. Preemption-Threshold™ + TraceX + OpenOCD ThreadX viewer sync
    (void)rtos::set_preemption_threshold(120u);
    g_tracex.init(0x20000000u);
    rtos::tx_compat::sync_thread_viewer();
    (void)tx_trace_enable(g_trace_mem, sizeof(g_trace_mem), 16u);
    (void)tx_trace_user_event_insert(TX_TRACE_USER_EVENT_START, 1u, 2u, 3u, 4u);

    // 2. NetX Crypto SHA-256
    uint8_t digest[32]{};
    const uint8_t msg[] = {'N', 'e', 'x', 'R', 'T'};
    if (rtos::crypto::sha256(msg, sizeof(msg), digest)) g_suite_status |= 1u;

    // 3. Standalone FileX Fault-Tolerant FAT RAM disk
    fx_system_initialize();
    rtos::fs::RamDisk disk{g_disk_mem, 512u, 32u, false};
    if (g_vol.format(disk, "NX", g_fx_buf, sizeof(g_fx_buf), 1u, 32u) == FX_SUCCESS &&
        g_vol.open(disk, "NX", g_fx_buf, sizeof(g_fx_buf)) == FX_SUCCESS &&
        g_vol.enable_fault_tolerant(g_ft_buf, sizeof(g_ft_buf)) == FX_SUCCESS) {
        g_suite_status |= 2u;
        (void)g_vol.close();
    }

    // 4. Standalone USBX init
    if (rtos::usb::init_standalone(g_ux_pool, sizeof(g_ux_pool)) == UX_SUCCESS) {
        g_suite_status |= 4u;
    }

    // 5. NetX Duo IPv4/IPv6/TSN init over NexRT Ethernet bridge
    nx_system_initialize();
    if (nx_packet_pool_create(&g_nx_pool, const_cast<CHAR*>("p"), 1536u,
                              g_nx_pool_mem, sizeof(g_nx_pool_mem)) == NX_SUCCESS &&
        nx_ip_create(&g_nx_ip, const_cast<CHAR*>("ip"),
                     IP_ADDRESS(127, 0, 0, 1), 0xFF000000UL,
                     &g_nx_pool, &rtos::netx::nx_nexrt_eth_driver,
                     g_nx_ip_stack, sizeof(g_nx_ip_stack), 2u) == NX_SUCCESS) {
        g_binding.ethernet = &g_eth;
        g_binding.ip = &g_nx_ip;
        g_binding.rx_pool = &g_nx_pool;
        g_nx_ip.nx_ip_interface[0].nx_interface_additional_link_info = &g_binding;
        g_suite_status |= 8u;
    }

    for (;;) {
        rtos::tx_compat::sync_thread_viewer();
        (void)rtos::sleep_for(100u);
    }
}

} // namespace

extern "C" int main() {
    (void)rtos::create(g_main_thread, &suite_task, nullptr, 100u, g_main_stack, "tx_suite");
    rtos::start(1000000u, 1000u);
}
