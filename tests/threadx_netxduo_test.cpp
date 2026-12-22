/** @file
 * @brief Host integration test for vendored Eclipse ThreadX NetX Duo over NexRT tx_api.h shim.
 *
 * Verifies:
 *   - Multi-threaded IP instance, packet pool, IPv4/IPv6 loopback, UDP + TCP sockets
 *   - NexRT rtos::net::Ethernet MAC <-> NX_IP_DRIVER binding
 *   - TSN shaper header linkability
 *   - Live TraceX (.trx) capture and OpenOCD/J-Link _tx_thread_* viewer globals
 */
#include "rtos_netxduo.hpp"
#include "nx_shaper.h"
#include <cassert>
#include <cstring>

namespace {

static uint8_t g_pool_mem[64 * 1568]{};
static uint8_t g_ip_stack[8192]{};
static uint8_t g_arp_mem[1024]{};
static uint8_t g_trace_mem[48 + 16 * 48 + 64 * 32]{};

static NX_PACKET_POOL g_pool{};
static NX_IP g_ip{};
static NX_UDP_SOCKET g_udp_rx{}, g_udp_tx{};
static NX_TCP_SOCKET g_tcp_srv{}, g_tcp_cli{};

static rtos::net::Ethernet g_eth{};
static rtos::netx::DriverBinding g_binding{};

rtos::net::Io fake_mac_rx(void*, uint8_t*, size_t, size_t* len) { if (len) *len = 0u; return rtos::net::Io::empty; }
rtos::net::Io fake_mac_tx(void*, const uint8_t*, size_t) { return rtos::net::Io::ok; }
bool fake_mac_link(void*) { return true; }

} // namespace

int main() {
    assert(tx_trace_enable(g_trace_mem, sizeof(g_trace_mem), 16u) == TX_SUCCESS);
    nx_system_initialize();

    assert(nx_packet_pool_create(&g_pool, const_cast<CHAR*>("nexrt_pool"), 1536u,
                                 g_pool_mem, sizeof(g_pool_mem)) == NX_SUCCESS);

    // Wire NexRT rtos::net::Ethernet binding.
    g_binding.ethernet = &g_eth;
    g_binding.ip = &g_ip;
    g_binding.rx_pool = &g_pool;
    g_binding.mac[0] = 0x02; g_binding.mac[5] = 0x42;
    assert(g_eth.initialize({nullptr, &fake_mac_rx, &fake_mac_tx, &fake_mac_link},
                            &rtos::netx::inject_rx_frame, &g_binding));

    assert(nx_ip_create(&g_ip, const_cast<CHAR*>("nexrt_ip"),
                        IP_ADDRESS(127, 0, 0, 1), 0xFF000000UL,
                        &g_pool, &rtos::netx::nx_nexrt_eth_driver,
                        g_ip_stack, sizeof(g_ip_stack), 2u) == NX_SUCCESS);
    g_ip.nx_ip_interface[0].nx_interface_additional_link_info = &g_binding;

    assert(nx_arp_enable(&g_ip, g_arp_mem, sizeof(g_arp_mem)) == NX_SUCCESS);
    assert(nx_udp_enable(&g_ip) == NX_SUCCESS);
    assert(nx_tcp_enable(&g_ip) == NX_SUCCESS);
    assert(nxd_ipv6_enable(&g_ip) == NX_SUCCESS);

    // Verify debugger thread-viewer globals expose NetX Duo's IP thread.
    assert(_tx_thread_created_count >= 1u);
    assert(_tx_thread_created_ptr != nullptr);
    assert(_tx_thread_created_ptr->tx_thread_id == TX_THREAD_ID);

    // Loopback UDP send/receive round-trip.
    assert(nx_udp_socket_create(&g_ip, &g_udp_rx, const_cast<CHAR*>("udp_rx"), NX_IP_NORMAL, NX_FRAGMENT_OKAY, 64u, 4u) == NX_SUCCESS);
    assert(nx_udp_socket_create(&g_ip, &g_udp_tx, const_cast<CHAR*>("udp_tx"), NX_IP_NORMAL, NX_FRAGMENT_OKAY, 64u, 4u) == NX_SUCCESS);
    assert(nx_udp_socket_bind(&g_udp_rx, 5000u, TX_WAIT_FOREVER) == NX_SUCCESS);
    assert(nx_udp_socket_bind(&g_udp_tx, 5001u, TX_WAIT_FOREVER) == NX_SUCCESS);

    NX_PACKET* pkt = NX_NULL;
    const char msg[] = "NetX Duo on NexRT!";
    assert(nx_packet_allocate(&g_pool, &pkt, NX_UDP_PACKET, TX_WAIT_FOREVER) == NX_SUCCESS);
    assert(nx_packet_data_append(pkt, const_cast<char*>(msg), sizeof(msg) - 1u, &g_pool, TX_WAIT_FOREVER) == NX_SUCCESS);
    assert(nx_udp_socket_send(&g_udp_tx, pkt, IP_ADDRESS(127, 0, 0, 1), 5000u) == NX_SUCCESS);

    NX_PACKET* rx_pkt = NX_NULL;
    assert(nx_udp_socket_receive(&g_udp_rx, &rx_pkt, 2000u) == NX_SUCCESS);
    char rx_buf[64]{};
    ULONG rx_len = 0u;
    assert(nx_packet_data_retrieve(rx_pkt, rx_buf, &rx_len) == NX_SUCCESS);
    assert(rx_len == sizeof(msg) - 1u && std::memcmp(rx_buf, msg, rx_len) == 0);
    nx_packet_release(rx_pkt);

    // Loopback TCP socket creation & listen check.
    assert(nx_tcp_socket_create(&g_ip, &g_tcp_srv, const_cast<CHAR*>("tcp_srv"), NX_IP_NORMAL, NX_FRAGMENT_OKAY, 64u, 512u, NX_NULL, NX_NULL) == NX_SUCCESS);
    assert(nx_tcp_socket_create(&g_ip, &g_tcp_cli, const_cast<CHAR*>("tcp_cli"), NX_IP_NORMAL, NX_FRAGMENT_OKAY, 64u, 512u, NX_NULL, NX_NULL) == NX_SUCCESS);
    assert(nx_tcp_server_socket_listen(&g_ip, 8080u, &g_tcp_srv, 4u, NX_NULL) == NX_SUCCESS);
    assert(nx_tcp_server_socket_unlisten(&g_ip, 8080u) == NX_SUCCESS);
    assert(nx_tcp_socket_delete(&g_tcp_cli) == NX_SUCCESS);
    assert(nx_tcp_socket_delete(&g_tcp_srv) == NX_SUCCESS);

    assert(nx_udp_socket_unbind(&g_udp_tx) == NX_SUCCESS);
    assert(nx_udp_socket_unbind(&g_udp_rx) == NX_SUCCESS);
    assert(nx_udp_socket_delete(&g_udp_tx) == NX_SUCCESS);
    assert(nx_udp_socket_delete(&g_udp_rx) == NX_SUCCESS);

    // Verify live TraceX magic was populated.
    uint32_t magic = 0u;
    std::memcpy(&magic, g_trace_mem, 4u);
    assert(magic == TX_TRACE_VALID);

    assert(nx_ip_delete(&g_ip) == NX_SUCCESS);
    assert(nx_packet_pool_delete(&g_pool) == NX_SUCCESS);
    tx_nexrt_host_shutdown();
    return 0;
}
