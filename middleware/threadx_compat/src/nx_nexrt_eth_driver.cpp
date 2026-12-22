/**
 * @file nx_nexrt_eth_driver.cpp
 * @brief Zero-heap NetX Duo NX_IP_DRIVER adapter layered over rtos::net::Ethernet.
 */
#include "rtos_netxduo.hpp"
#include "nx_arp.h"
#include "nx_ip.h"
#include <string.h>

extern "C" {
CHAR _nx_version_id[] = "NetXDuo-NexRT 6.5 (Zero-Heap)";
}

namespace rtos::netx {

bool inject_rx_frame(void* binding_ctx, const uint8_t* frame, size_t length) {
    auto* b = static_cast<DriverBinding*>(binding_ctx);
    if (!b || !b->ip || !b->rx_pool || !frame || length < 14u) return false;

    NX_PACKET* pkt = NX_NULL;
    if (nx_packet_allocate(b->rx_pool, &pkt, NX_RECEIVE_PACKET, NX_NO_WAIT) != NX_SUCCESS) {
        b->rx_drops++;
        return false;
    }
    if (nx_packet_data_append(pkt, const_cast<uint8_t*>(frame), static_cast<ULONG>(length),
                              b->rx_pool, NX_NO_WAIT) != NX_SUCCESS) {
        nx_packet_release(pkt);
        b->rx_drops++;
        return false;
    }
    const uint16_t ethertype = static_cast<uint16_t>((frame[12] << 8) | frame[13]);
    pkt->nx_packet_prepend_ptr += 14u;
    pkt->nx_packet_length -= 14u;
    pkt->nx_packet_address.nx_packet_interface_ptr = &b->ip->nx_ip_interface[0];
    b->rx_packets++;

    if (ethertype == 0x0800u || ethertype == 0x86DDu) {
        _nx_ip_packet_deferred_receive(b->ip, pkt);
    } else if (ethertype == 0x0806u) {
        _nx_arp_packet_deferred_receive(b->ip, pkt);
    } else {
        nx_packet_release(pkt);
    }
    return true;
}

extern "C" VOID nx_nexrt_eth_driver(NX_IP_DRIVER* req) {
    if (!req) return;
    req->nx_ip_driver_status = NX_SUCCESS;
    auto* iface = req->nx_ip_driver_interface;
    auto* b = iface ? static_cast<DriverBinding*>(iface->nx_interface_additional_link_info) : nullptr;

    switch (req->nx_ip_driver_command) {
        case NX_LINK_INITIALIZE:
            if (iface) {
                iface->nx_interface_link_up = NX_FALSE;
                iface->nx_interface_ip_mtu_size = 1500u;
                iface->nx_interface_address_mapping_needed = NX_TRUE;
                if (b) {
                    iface->nx_interface_physical_address_msw =
                        (static_cast<ULONG>(b->mac[0]) << 8) | static_cast<ULONG>(b->mac[1]);
                    iface->nx_interface_physical_address_lsw =
                        (static_cast<ULONG>(b->mac[2]) << 24) | (static_cast<ULONG>(b->mac[3]) << 16) |
                        (static_cast<ULONG>(b->mac[4]) << 8) | static_cast<ULONG>(b->mac[5]);
                }
            }
            break;
        case NX_LINK_ENABLE:
            if (iface) iface->nx_interface_link_up = b ? (b->link_up ? NX_TRUE : NX_FALSE) : NX_TRUE;
            if (req->nx_ip_driver_ptr) req->nx_ip_driver_ptr->nx_ip_driver_link_up = iface ? iface->nx_interface_link_up : NX_TRUE;
            break;
        case NX_LINK_DISABLE:
            if (iface) iface->nx_interface_link_up = NX_FALSE;
            if (req->nx_ip_driver_ptr) req->nx_ip_driver_ptr->nx_ip_driver_link_up = NX_FALSE;
            break;
        case NX_LINK_PACKET_SEND:
        case NX_LINK_PACKET_BROADCAST:
        case NX_LINK_ARP_SEND:
        case NX_LINK_ARP_RESPONSE_SEND: {
            NX_PACKET* pkt = req->nx_ip_driver_packet;
            if (pkt && b && b->ethernet) {
                static uint8_t tx_frame[1536];
                const uint32_t msw = req->nx_ip_driver_physical_address_msw;
                const uint32_t lsw = req->nx_ip_driver_physical_address_lsw;
                tx_frame[0] = static_cast<uint8_t>((msw >> 8) & 0xFFu);
                tx_frame[1] = static_cast<uint8_t>(msw & 0xFFu);
                tx_frame[2] = static_cast<uint8_t>((lsw >> 24) & 0xFFu);
                tx_frame[3] = static_cast<uint8_t>((lsw >> 16) & 0xFFu);
                tx_frame[4] = static_cast<uint8_t>((lsw >> 8) & 0xFFu);
                tx_frame[5] = static_cast<uint8_t>(lsw & 0xFFu);
                memcpy(tx_frame + 6, b->mac, 6u);
                const uint16_t et = (req->nx_ip_driver_command == NX_LINK_ARP_SEND ||
                                     req->nx_ip_driver_command == NX_LINK_ARP_RESPONSE_SEND) ? 0x0806u : 0x0800u;
                tx_frame[12] = static_cast<uint8_t>((et >> 8) & 0xFFu);
                tx_frame[13] = static_cast<uint8_t>(et & 0xFFu);
                ULONG copied = 0u;
                if (nx_packet_data_extract_offset(pkt, 0u, tx_frame + 14,
                                                  sizeof(tx_frame) - 14u, &copied) == NX_SUCCESS) {
                    (void)b->ethernet->send(tx_frame, static_cast<size_t>(14u + copied));
                    b->tx_packets++;
                }
            }
            if (pkt) nx_packet_transmit_release(pkt);
            break;
        }
        case NX_LINK_GET_STATUS:
            if (req->nx_ip_driver_return_ptr) {
                *req->nx_ip_driver_return_ptr = iface && iface->nx_interface_link_up ? NX_TRUE : NX_FALSE;
            }
            break;
        case NX_LINK_DEFERRED_PROCESSING:
            break;
        case NX_LINK_MULTICAST_JOIN:
        case NX_LINK_MULTICAST_LEAVE:
        case NX_LINK_SET_PHYSICAL_ADDRESS:
        case NX_LINK_USER_COMMAND:
            break;
        default:
            req->nx_ip_driver_status = NX_UNHANDLED_COMMAND;
            break;
    }
}

} // namespace rtos::netx
