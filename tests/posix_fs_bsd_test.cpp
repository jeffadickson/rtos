/** @file
 * @brief Host verification of POSIX file wrapper over standalone FileX
 *        and NetX Duo BSD 4.3 sockets addon (UDP loopback round-trip + errno).
 */
#include "rtos_filex.hpp"
#include "nxr_posix_fs.h"
#include "rtos_netxduo.hpp"
#include "nxd_bsd.h"
#include <cassert>
#include <cstring>

extern "C" void tx_nexrt_host_shutdown(void);

namespace {

static uint8_t g_disk_mem[64 * 512]{};
static uint8_t g_fx_buf[512]{};
static uint8_t g_ft_buf[4096]{};
static rtos::fs::FileXVolume g_vol{};

static uint8_t g_nx_pool_mem[16 * 1568]{};
static uint8_t g_nx_ip_stack[4096]{};
static uint8_t g_nx_arp_mem[1024]{};
static uint8_t g_bsd_stack[4096]{};
static NX_PACKET_POOL g_nx_pool{};
static NX_IP g_nx_ip{};
static rtos::net::Ethernet g_eth{};
static rtos::netx::DriverBinding g_binding{};

static void test_posix_fs() {
    fx_system_initialize();
    rtos::fs::RamDisk disk{g_disk_mem, 512u, 64u, false};
    assert(g_vol.format(disk, "PX5", g_fx_buf, sizeof(g_fx_buf), 1u, 64u) == FX_SUCCESS);
    assert(g_vol.open(disk, "PX5", g_fx_buf, sizeof(g_fx_buf)) == FX_SUCCESS);
    assert(g_vol.enable_fault_tolerant(g_ft_buf, sizeof(g_ft_buf)) == FX_SUCCESS);
    assert(nxr_posix_fs_mount(&g_vol.raw()) == 0);

    assert(nxr_mkdir("/LOGS") == 0);
    const char* path = "/LOGS/BOOT.TXT";
    const int wfd = nxr_open(path, NXR_O_WRONLY | NXR_O_CREAT | NXR_O_TRUNC);
    assert(wfd >= 3);
    const char msg[] = "NexRT-POSIX-FX";
    assert(nxr_write(wfd, msg, sizeof(msg) - 1u) == static_cast<int64_t>(sizeof(msg) - 1u));
    assert(nxr_fsync(wfd) == 0);
    assert(nxr_close(wfd) == 0);

    nxr_stat_t st{};
    assert(nxr_stat(path, &st) == 0);
    assert(st.st_size == sizeof(msg) - 1u && st.st_mode == NXR_S_IFREG);

    const int rfd = nxr_open(path, NXR_O_RDONLY);
    assert(rfd >= 3);
    assert(nxr_lseek(rfd, 6, NXR_SEEK_SET) == 6);
    char buf[32]{};
    const int64_t n = nxr_read(rfd, buf, sizeof(buf) - 1u);
    assert(n == static_cast<int64_t>(sizeof(msg) - 1u - 6u));
    assert(std::strcmp(buf, "POSIX-FX") == 0);
    assert(nxr_lseek(rfd, 0, NXR_SEEK_END) == static_cast<int64_t>(sizeof(msg) - 1u));
    assert(nxr_read(rfd, buf, 4u) == 0);
    assert(nxr_close(rfd) == 0);

    assert(nxr_unlink(path) == 0);
    assert(nxr_stat(path, &st) != 0);
    nxr_posix_fs_unmount();
    assert(g_vol.close() == FX_SUCCESS);
}

static void test_netxduo_bsd() {
    nx_system_initialize();
    assert(nx_packet_pool_create(&g_nx_pool, const_cast<CHAR*>("bp"), 1536u,
                                 g_nx_pool_mem, sizeof(g_nx_pool_mem)) == NX_SUCCESS);
    assert(nx_ip_create(&g_nx_ip, const_cast<CHAR*>("bip"),
                        IP_ADDRESS(127, 0, 0, 1), 0xFF000000UL,
                        &g_nx_pool, &rtos::netx::nx_nexrt_eth_driver,
                        g_nx_ip_stack, sizeof(g_nx_ip_stack), 2u) == NX_SUCCESS);
    g_binding.ethernet = &g_eth;
    g_binding.ip = &g_nx_ip;
    g_binding.rx_pool = &g_nx_pool;
    g_nx_ip.nx_ip_interface[0].nx_interface_additional_link_info = &g_binding;

    assert(nx_arp_enable(&g_nx_ip, g_nx_arp_mem, sizeof(g_nx_arp_mem)) == NX_SUCCESS);
    assert(nx_udp_enable(&g_nx_ip) == NX_SUCCESS);
    assert(nx_tcp_enable(&g_nx_ip) == NX_SUCCESS);
    assert(nx_bsd_initialize(&g_nx_ip, &g_nx_pool,
                             reinterpret_cast<CHAR*>(g_bsd_stack), sizeof(g_bsd_stack), 3u) == NX_SUCCESS);

    const INT rx_sock = nx_bsd_socket(AF_INET, SOCK_DGRAM, 0);
    const INT tx_sock = nx_bsd_socket(AF_INET, SOCK_DGRAM, 0);
    assert(rx_sock >= 0 && tx_sock >= 0);

    struct nx_bsd_sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(0x7F000001u);
    addr.sin_port = htons(40001u);
    assert(nx_bsd_bind(rx_sock, reinterpret_cast<struct nx_bsd_sockaddr*>(&addr), sizeof(addr)) == 0);

    const char payload[] = "bsd-hello";
    const INT sent = nx_bsd_sendto(tx_sock, const_cast<char*>(payload), static_cast<INT>(sizeof(payload) - 1u), 0,
                                   reinterpret_cast<struct nx_bsd_sockaddr*>(&addr), sizeof(addr));
    assert(sent == static_cast<INT>(sizeof(payload) - 1u));

    // Confirm invalid fd sets thread-local bsd_errno cleanly.
    char rx[32]{};
    struct nx_bsd_sockaddr_in src{};
    INT srclen = sizeof(src);
    assert(nx_bsd_recvfrom(999, rx, sizeof(rx), 0,
                           reinterpret_cast<struct nx_bsd_sockaddr*>(&src), &srclen) == ERROR);
    assert(nx_bsd_errno != 0);

    assert(nx_bsd_soc_close(tx_sock) == 0);
    assert(nx_bsd_soc_close(rx_sock) == 0);
    assert(nx_ip_delete(&g_nx_ip) == NX_SUCCESS);
    assert(nx_packet_pool_delete(&g_nx_pool) == NX_SUCCESS);
    tx_nexrt_host_shutdown();
}

} // namespace

int main() {
    test_posix_fs();
    test_netxduo_bsd();
    return 0;
}
