#pragma once
/** @file
 * @brief Portable, zero-heap static IPv4/ARP/ICMP/DHCP/TCP/HTTP stack for NexRT.
 *
 * Layered directly over rtos::net::Ethernet and rtos::web::Session. Host-testable
 * with zero hardware dependencies.
 */
#include "rtos_ethernet.hpp"
#include "rtos_web.hpp"
#include <stddef.h>
#include <stdint.h>

namespace pico2w {

struct Ip4 {
    uint8_t b[4]{};
    constexpr Ip4() = default;
    constexpr Ip4(uint8_t a, uint8_t c, uint8_t d, uint8_t e) : b{a, c, d, e} {}
    constexpr bool operator==(const Ip4& o) const {
        return b[0] == o.b[0] && b[1] == o.b[1] && b[2] == o.b[2] && b[3] == o.b[3];
    }
    constexpr bool is_zero() const { return b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0; }
};

using DynamicStatusFn = rtos::static_storage::Bytes (*)(void* ctx, uint8_t* out, size_t cap);

class NetStack {
public:
    static constexpr size_t kArpEntries = 8u;
    static constexpr size_t kTcpSlots = 4u;
    static constexpr size_t kDhcpLeases = 16u;

    struct Config {
        uint8_t mac[6]{};
        Ip4 ip{192, 168, 4, 1};
        Ip4 netmask{255, 255, 255, 0};
        Ip4 gateway{192, 168, 4, 1};
        bool dhcp_server{true};
        bool dhcp_client{false};
        const rtos::web::Asset* static_assets{nullptr};
        size_t static_asset_count{0u};
        DynamicStatusFn status_json{nullptr};
        void* status_ctx{nullptr};
    };

    struct Stats {
        uint32_t arp_replies{};
        uint32_t icmp_replies{};
        uint32_t dhcp_leases_issued{};
        uint32_t dhcp_client_acks{};
        uint32_t tcp_connections{};
        uint32_t http_responses{};
    };

    constexpr NetStack() = default;
    NetStack(const NetStack&) = delete;
    NetStack& operator=(const NetStack&) = delete;

    bool initialize(rtos::net::Mac mac_driver, const Config& cfg);
    void set_ip(Ip4 ip, Ip4 mask, Ip4 gw);
    Ip4 ip() const { return cfg_.ip; }
    bool dhcp_bound() const { return dhcp_bound_; }
    Stats stats() const { return stats_; }

    /// Poll RX frames, advance DHCP client retries, and pump HTTP/TCP sessions.
    void poll(uint64_t now_ms);

    /// Explicitly trigger a DHCP DISCOVER (STA mode).
    void send_dhcp_discover();

    // Invoked by rtos::net::Ethernet RX input callback.
    bool on_frame(const uint8_t* frame, size_t len);

    // Public helper for computing RFC 1071 ones-complement checksum.
    static uint16_t inet_checksum(const uint8_t* data, size_t len, uint32_t init = 0u);

private:
    struct ArpEntry {
        bool valid{};
        Ip4 ip{};
        uint8_t mac[6]{};
    };

    struct DhcpLease {
        bool used{};
        uint8_t mac[6]{};
        Ip4 ip{};
    };

    enum class TcpState : uint8_t { closed, established, fin_wait };

    struct TcpSlot {
        TcpState state{TcpState::closed};
        uint8_t peer_mac[6]{};
        Ip4 peer_ip{};
        uint16_t peer_port{};
        uint32_t local_seq{};
        uint32_t peer_seq{};
        rtos::web::Session http{};
        rtos::web::Asset assets[4]{};
        uint8_t status_buf[512]{};
        bool sent_fin{};
        uint8_t tx_accum[512]{};
        size_t tx_len{};
    };

    rtos::net::Ethernet eth_{};
    Config cfg_{};
    Stats stats_{};
    ArpEntry arp_[kArpEntries]{};
    DhcpLease leases_[kDhcpLeases]{};
    TcpSlot tcp_[kTcpSlots]{};
    bool dhcp_bound_{false};
    uint32_t dhcp_xid_{0x4E585254u};
    uint64_t dhcp_last_ms_{0u};
    uint8_t tx_frame_[rtos::net::frame_capacity]{};

    static bool eth_input(void* ctx, const uint8_t* frame, size_t len);
    void arp_learn(Ip4 ip, const uint8_t mac[6]);
    bool arp_lookup(Ip4 ip, uint8_t out_mac[6]) const;
    void handle_arp(const uint8_t* frame, size_t len);
    void handle_ipv4(const uint8_t* frame, size_t len, uint64_t now_ms);
    void handle_icmp(const uint8_t* eth_hdr, const uint8_t* ip, size_t ip_hdr_len, size_t ip_total);
    void handle_udp(const uint8_t* eth_hdr, const uint8_t* ip, size_t ip_hdr_len, size_t ip_total);
    void handle_dhcp_server(const uint8_t* src_mac, const uint8_t* dhcp, size_t len);
    void handle_dhcp_client(const uint8_t* dhcp, size_t len);
    void handle_tcp(const uint8_t* eth_hdr, const uint8_t* ip, size_t ip_hdr_len, size_t ip_total, uint64_t now_ms);
    void send_eth_ipv4(const uint8_t dst_mac[6], Ip4 dst_ip, uint8_t proto, const uint8_t* payload, size_t payload_len, Ip4 src_ip_override = {});
    void send_tcp_seg(TcpSlot& s, uint8_t flags, const uint8_t* payload, size_t len);
    void send_dhcp_request(Ip4 offered_ip, Ip4 server_ip);
    static int tcp_http_write(void* ctx, const uint8_t* data, size_t len);
};

} // namespace pico2w
