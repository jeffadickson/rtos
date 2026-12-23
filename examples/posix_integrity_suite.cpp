/** @file
 * @brief Zero-heap firmware showcase combining PX5-inspired features on NexRT:
 *   - RTOS_INTEGRITY_CHECK control-block + pointer-mangling protection
 *   - Zero-heap POSIX pthreads + Pthreads+ (Fast Queue, Event Flags, Memory Pool)
 *   - POSIX file API over standalone Fault-Tolerant FileX
 *   - NetX Duo IPv4/IPv6 + TSN + BSD 4.3 sockets (nx_bsd_*)
 */
#include "rtos.hpp"
#include "rtos_integrity.hpp"
#include "nxr_pthread.h"
#include "nxr_posix_fs.h"
#include "rtos_filex.hpp"
#include "rtos_netxduo.hpp"
#include "nxd_bsd.h"

namespace {

static nxr_pthread_tcb_t g_main_tcb{};
static rtos::Stack<4096> g_main_stack{};
static nxr_pthread_mutex_t g_mtx{};
static nxr_pthread_fastqueue_t g_fq{};
static uint32_t g_fq_buf[4]{};
static nxr_pthread_mempool_t g_mp{};
alignas(8) static uint8_t g_mp_buf[4u * 16u]{};

static uint8_t g_disk_mem[32 * 512]{};
static uint8_t g_fx_buf[512]{};
static uint8_t g_ft_buf[2048]{};
static rtos::fs::FileXVolume g_vol{};

static uint8_t g_nx_pool_mem[8 * 1568]{};
static uint8_t g_nx_ip_stack[2048]{};
static uint8_t g_bsd_stack[2048]{};
static NX_PACKET_POOL g_nx_pool{};
static NX_IP g_nx_ip{};
static rtos::net::Ethernet g_eth{};
static rtos::netx::DriverBinding g_binding{};

static volatile uint32_t g_status = 0u;

void* suite_entry(void*) {
    // 1. POSIX mutex + Pthreads+ fast queue + memory pool.
    if (nxr_pthread_mutex_init(&g_mtx, nullptr) == 0 &&
        nxr_pthread_mutex_lock(&g_mtx) == 0 &&
        nxr_pthread_mutex_unlock(&g_mtx) == 0) {
        g_status |= 1u;
    }
    uint32_t msg = 0x55AAu, got = 0u;
    if (nxr_pthread_fastqueue_create(&g_fq, g_fq_buf, sizeof(uint32_t), 4u) == 0 &&
        nxr_pthread_fastqueue_trysend(&g_fq, &msg) == 0 &&
        nxr_pthread_fastqueue_tryreceive(&g_fq, &got) == 0 && got == msg) {
        g_status |= 2u;
    }
    void* blk = nullptr;
    if (nxr_pthread_mempool_create(&g_mp, g_mp_buf, sizeof(g_mp_buf), 16u) == 0 &&
        nxr_pthread_mempool_tryallocate(&g_mp, &blk) == 0 &&
        nxr_pthread_mempool_release(&g_mp, blk) == 0) {
        g_status |= 4u;
    }

    // 2. POSIX file wrapper over standalone Fault-Tolerant FileX.
    fx_system_initialize();
    rtos::fs::RamDisk disk{g_disk_mem, 512u, 32u, false};
    if (g_vol.format(disk, "NX", g_fx_buf, sizeof(g_fx_buf), 1u, 32u) == FX_SUCCESS &&
        g_vol.open(disk, "NX", g_fx_buf, sizeof(g_fx_buf)) == FX_SUCCESS &&
        g_vol.enable_fault_tolerant(g_ft_buf, sizeof(g_ft_buf)) == FX_SUCCESS &&
        nxr_posix_fs_mount(&g_vol.raw()) == 0) {
        const int fd = nxr_open("/OK.TXT", NXR_O_WRONLY | NXR_O_CREAT | NXR_O_TRUNC);
        if (fd >= 3) {
            (void)nxr_write(fd, "OK", 2u);
            (void)nxr_close(fd);
            g_status |= 8u;
        }
    }

    // 3. NetX Duo + BSD 4.3 sockets addon.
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
        if (nx_udp_enable(&g_nx_ip) == NX_SUCCESS &&
            nx_bsd_initialize(&g_nx_ip, &g_nx_pool,
                              reinterpret_cast<CHAR*>(g_bsd_stack), sizeof(g_bsd_stack), 3u) == NX_SUCCESS) {
            const INT s = nx_bsd_socket(AF_INET, SOCK_DGRAM, 0);
            if (s >= 0) {
                (void)nx_bsd_soc_close(s);
                g_status |= 16u;
            }
        }
    }

    for (;;) {
        (void)nxr_usleep(100000u);
    }
}

} // namespace

extern "C" int main() {
    nxr_pthread_attr_t attr{};
    (void)nxr_pthread_attr_init(&attr);
    (void)nxr_pthread_attr_setstack(&attr, g_main_stack.words, sizeof(g_main_stack));
    (void)nxr_pthread_attr_setcontroladdr(&attr, &g_main_tcb);
    (void)nxr_pthread_attr_setname(&attr, "posix_suite");
    nxr_sched_param_t sp{100};
    (void)nxr_pthread_attr_setschedparam(&attr, &sp);
    (void)nxr_pthread_attr_setpreemptionthreshold(&attr, 120);
    nxr_pthread_t th = nullptr;
    (void)nxr_pthread_create(&th, &attr, &suite_entry, nullptr);
    rtos::start(1000000u, 1000u);
}
