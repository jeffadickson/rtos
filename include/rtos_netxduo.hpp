#pragma once
/**
 * @file rtos_netxduo.hpp
 * @brief Bridge connecting NexRT's zero-heap rtos::net::Ethernet MAC to NetX Duo NX_IP_DRIVER.
 */
#include <stddef.h>
#include <stdint.h>
#include "tx_api.h"
#include "nx_api.h"
#include "rtos_ethernet.hpp"

namespace rtos::netx {

struct DriverBinding {
    rtos::net::Ethernet* ethernet{};
    NX_IP* ip{};
    NX_PACKET_POOL* rx_pool{};
    uint8_t mac[6]{};
    uint32_t rx_packets{};
    uint32_t tx_packets{};
    uint32_t rx_drops{};
    bool link_up{true};
};

/// NetX Duo link driver entry point backed by rtos::net::Ethernet.
extern "C" VOID nx_nexrt_eth_driver(NX_IP_DRIVER* req);

/// Feed a raw Ethernet frame received from rtos::net::Ethernet::poll() into NetX Duo.
bool inject_rx_frame(void* binding_ctx, const uint8_t* frame, size_t length);

} // namespace rtos::netx
