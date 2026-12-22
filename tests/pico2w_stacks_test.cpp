/** @file
 * @brief Host unit tests for the portable zero-heap Pico 2 W IPv4/HTTP and BLE GATT stacks.
 */
#include "ble_stack.hpp"
#include "net_stack.hpp"
#include "rtos_web.hpp"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

inline uint16_t rd16be(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
}
inline uint32_t rd32be(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline void wr16be(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}
inline void wr32be(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}
inline uint16_t rd16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8));
}
inline void wr16le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>(v >> 8);
}

struct MockMac {
    bool link{true};
    std::vector<std::vector<uint8_t>> rx_queue{};
    std::vector<std::vector<uint8_t>> tx_frames{};

    void push_rx(std::vector<uint8_t> f) { rx_queue.push_back(std::move(f)); }
    std::vector<uint8_t> pop_tx() {
        assert(!tx_frames.empty());
        auto f = std::move(tx_frames.front());
        tx_frames.erase(tx_frames.begin());
        return f;
    }

    static bool link_up(void* ctx) { return static_cast<MockMac*>(ctx)->link; }
    static rtos::net::Io receive(void* ctx, uint8_t* frame, size_t cap, size_t* len) {
        auto* m = static_cast<MockMac*>(ctx);
        if (m->rx_queue.empty()) return rtos::net::Io::empty;
        const auto& front = m->rx_queue.front();
        if (front.size() > cap) return rtos::net::Io::error;
        std::memcpy(frame, front.data(), front.size());
        if (len) *len = front.size();
        m->rx_queue.erase(m->rx_queue.begin());
        return rtos::net::Io::ok;
    }
    static rtos::net::Io transmit(void* ctx, const uint8_t* frame, size_t len) {
        auto* m = static_cast<MockMac*>(ctx);
        m->tx_frames.emplace_back(frame, frame + len);
        return rtos::net::Io::ok;
    }

    rtos::net::Mac ops() {
        rtos::net::Mac m{};
        m.context = this;
        m.link_up = &MockMac::link_up;
        m.receive = &MockMac::receive;
        m.transmit = &MockMac::transmit;
        return m;
    }
};

constexpr uint8_t kServerMac[6] = {0x28, 0xCD, 0xC1, 0x01, 0x02, 0x03};
constexpr uint8_t kPeerMac[6]   = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
constexpr uint8_t kDhcpMagic[4] = {99, 130, 83, 99};

std::vector<uint8_t> make_eth_ipv4(const uint8_t dst_mac[6], const uint8_t src_mac[6],
                                   pico2w::Ip4 src_ip, pico2w::Ip4 dst_ip, uint8_t proto,
                                   const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> f(14u + 20u + payload.size(), 0u);
    std::memcpy(f.data(), dst_mac, 6u);
    std::memcpy(f.data() + 6u, src_mac, 6u);
    wr16be(f.data() + 12u, 0x0800u);
    uint8_t* ip = f.data() + 14u;
    ip[0] = 0x45u;
    wr16be(ip + 2u, static_cast<uint16_t>(20u + payload.size()));
    ip[8] = 64u;
    ip[9] = proto;
    std::memcpy(ip + 12u, src_ip.b, 4u);
    std::memcpy(ip + 16u, dst_ip.b, 4u);
    wr16be(ip + 10u, pico2w::NetStack::inet_checksum(ip, 20u));
    std::memcpy(ip + 20u, payload.data(), payload.size());
    return f;
}

std::vector<uint8_t> make_dhcp_frame(const uint8_t src_mac[6], pico2w::Ip4 src_ip, pico2w::Ip4 dst_ip,
                                     uint16_t src_port, uint16_t dst_port, uint8_t op, uint32_t xid,
                                     const uint8_t chaddr[6], pico2w::Ip4 yiaddr, uint8_t msg_type,
                                     pico2w::Ip4 server_ip, pico2w::Ip4 mask, pico2w::Ip4 gw) {
    std::vector<uint8_t> udp(8u + 300u, 0u);
    wr16be(udp.data() + 0u, src_port);
    wr16be(udp.data() + 2u, dst_port);
    wr16be(udp.data() + 4u, static_cast<uint16_t>(udp.size()));
    uint8_t* d = udp.data() + 8u;
    d[0] = op; d[1] = 1u; d[2] = 6u;
    wr32be(d + 4u, xid);
    std::memcpy(d + 16u, yiaddr.b, 4u);
    std::memcpy(d + 28u, chaddr, 6u);
    std::memcpy(d + 236u, kDhcpMagic, 4u);
    size_t o = 240u;
    d[o++] = 53u; d[o++] = 1u; d[o++] = msg_type;
    if (!server_ip.is_zero()) {
        d[o++] = 54u; d[o++] = 4u; std::memcpy(d + o, server_ip.b, 4u); o += 4u;
    }
    if (!mask.is_zero()) {
        d[o++] = 1u; d[o++] = 4u; std::memcpy(d + o, mask.b, 4u); o += 4u;
    }
    if (!gw.is_zero()) {
        d[o++] = 3u; d[o++] = 4u; std::memcpy(d + o, gw.b, 4u); o += 4u;
    }
    d[o++] = 255u;
    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    return make_eth_ipv4(bcast, src_mac, src_ip, dst_ip, 17u, udp);
}

std::vector<uint8_t> make_tcp_frame(const uint8_t dst_mac[6], const uint8_t src_mac[6],
                                    pico2w::Ip4 src_ip, pico2w::Ip4 dst_ip,
                                    uint16_t src_port, uint16_t dst_port,
                                    uint32_t seq, uint32_t ack, uint8_t flags,
                                    const char* body = nullptr) {
    const size_t body_len = body ? std::strlen(body) : 0u;
    std::vector<uint8_t> seg(20u + body_len, 0u);
    wr16be(seg.data() + 0u, src_port);
    wr16be(seg.data() + 2u, dst_port);
    wr32be(seg.data() + 4u, seq);
    wr32be(seg.data() + 8u, ack);
    seg[12] = 0x50u;
    seg[13] = flags;
    wr16be(seg.data() + 14u, 1024u);
    if (body_len > 0u) std::memcpy(seg.data() + 20u, body, body_len);
    return make_eth_ipv4(dst_mac, src_mac, src_ip, dst_ip, 6u, seg);
}

rtos::static_storage::Bytes status_json_cb(void* ctx, uint8_t* out, size_t cap) {
    const uint32_t runs = *static_cast<uint32_t*>(ctx);
    rtos::web::JsonWriter w({out, cap});
    w.text("{\"board\":\"pico2w\",\"runs\":");
    w.unsigned_number(runs);
    w.text("}");
    assert(w.good());
    return w.finish();
}

void test_arp_icmp_dhcp_server_and_http() {
    MockMac mac;
    pico2w::NetStack stack;
    static const uint8_t kIndexHtml[] = "<html>NexRT Pico2W</html>";
    const rtos::web::Asset assets[] = {
        {"/", "text/html", {kIndexHtml, sizeof(kIndexHtml) - 1u}},
    };
    uint32_t runs = 42u;
    pico2w::NetStack::Config cfg{};
    std::memcpy(cfg.mac, kServerMac, 6u);
    cfg.ip = {192, 168, 4, 1};
    cfg.netmask = {255, 255, 255, 0};
    cfg.gateway = {192, 168, 4, 1};
    cfg.dhcp_server = true;
    cfg.dhcp_client = false;
    cfg.static_assets = assets;
    cfg.static_asset_count = 1u;
    cfg.status_json = &status_json_cb;
    cfg.status_ctx = &runs;
    assert(stack.initialize(mac.ops(), cfg));

    // 1. ARP Request -> ARP Reply
    std::vector<uint8_t> arp(42u, 0u);
    std::memset(arp.data(), 0xFF, 6u);
    std::memcpy(arp.data() + 6u, kPeerMac, 6u);
    wr16be(arp.data() + 12u, 0x0806u);
    wr16be(arp.data() + 14u, 1u);
    wr16be(arp.data() + 16u, 0x0800u);
    arp[18] = 6u; arp[19] = 4u;
    wr16be(arp.data() + 20u, 1u);
    std::memcpy(arp.data() + 22u, kPeerMac, 6u);
    const uint8_t peer_ip[4] = {192, 168, 4, 10};
    std::memcpy(arp.data() + 28u, peer_ip, 4u);
    std::memcpy(arp.data() + 38u, cfg.ip.b, 4u);
    mac.push_rx(arp);
    stack.poll(10u);
    assert(stack.stats().arp_replies == 1u);
    auto arp_rep = mac.pop_tx();
    assert(arp_rep.size() == 42u);
    assert(rd16be(arp_rep.data() + 12u) == 0x0806u);
    assert(rd16be(arp_rep.data() + 20u) == 2u);
    assert(std::memcmp(arp_rep.data() + 22u, kServerMac, 6u) == 0);
    assert(std::memcmp(arp_rep.data() + 28u, cfg.ip.b, 4u) == 0);
    assert(std::memcmp(arp_rep.data() + 32u, kPeerMac, 6u) == 0);

    // 2. ICMP Echo Request -> Echo Reply with valid checksum & payload
    std::vector<uint8_t> icmp = {8u, 0u, 0u, 0u, 0x12u, 0x34u, 0x00u, 0x01u, 'N', 'X', 'R', 'T'};
    wr16be(icmp.data() + 2u, pico2w::NetStack::inet_checksum(icmp.data(), icmp.size()));
    mac.push_rx(make_eth_ipv4(kServerMac, kPeerMac, {192, 168, 4, 10}, cfg.ip, 1u, icmp));
    stack.poll(20u);
    assert(stack.stats().icmp_replies == 1u);
    auto icmp_rep = mac.pop_tx();
    assert(icmp_rep.size() == 14u + 20u + icmp.size());
    assert(icmp_rep[14u + 20u] == 0u); // Echo Reply
    assert(pico2w::NetStack::inet_checksum(icmp_rep.data() + 14u, 20u) == 0u);
    assert(pico2w::NetStack::inet_checksum(icmp_rep.data() + 34u, icmp.size()) == 0u);
    assert(std::memcmp(icmp_rep.data() + 34u + 8u, "NXRT", 4u) == 0);

    // 3. DHCP Server: DISCOVER -> OFFER, REQUEST -> ACK
    mac.push_rx(make_dhcp_frame(kPeerMac, {0, 0, 0, 0}, {255, 255, 255, 255},
                                68u, 67u, 1u, 0xCAFEBABEu, kPeerMac, {}, 1u, {}, {}, {}));
    stack.poll(30u);
    auto offer = mac.pop_tx();
    assert(offer.size() == 14u + 20u + 8u + 300u);
    assert(offer[14u + 20u + 8u + 0u] == 2u); // BOOTREPLY
    assert(rd32be(offer.data() + 14u + 20u + 8u + 4u) == 0xCAFEBABEu);
    assert(offer[14u + 20u + 8u + 16u] == 192u && offer[14u + 20u + 8u + 19u] == 10u);
    assert(offer[14u + 20u + 8u + 242u] == 2u); // DHCPOFFER

    mac.push_rx(make_dhcp_frame(kPeerMac, {0, 0, 0, 0}, {255, 255, 255, 255},
                                68u, 67u, 1u, 0xCAFEBABEu, kPeerMac, {}, 3u, {}, {}, {}));
    stack.poll(40u);
    auto ack = mac.pop_tx();
    assert(stack.stats().dhcp_leases_issued == 1u);
    assert(ack[14u + 20u + 8u + 242u] == 5u); // DHCPACK
    assert(ack[14u + 20u + 8u + 19u] == 10u);

    // 4. TCP handshake + HTTP GET /
    auto check_http_get = [&](uint16_t sport, const char* req, const char* expected_substr) {
        mac.push_rx(make_tcp_frame(kServerMac, kPeerMac, {192, 168, 4, 10}, cfg.ip, sport, 80u, 100u, 0u, 0x02u));
        stack.poll(50u);
        auto syn_ack = mac.pop_tx();
        assert(syn_ack[14u + 20u + 13u] == 0x12u); // SYN|ACK
        const uint32_t srv_seq = rd32be(syn_ack.data() + 14u + 20u + 4u);

        mac.push_rx(make_tcp_frame(kServerMac, kPeerMac, {192, 168, 4, 10}, cfg.ip, sport, 80u, 101u, srv_seq + 1u, 0x18u, req));
        stack.poll(60u);
        // Expect ACK, HTTP payload segment(s), and FIN|ACK.
        std::string collected;
        bool saw_fin = false;
        while (!mac.tx_frames.empty()) {
            auto seg = mac.pop_tx();
            const uint8_t flags = seg[14u + 20u + 13u];
            if (seg.size() > 14u + 20u + 20u) {
                collected.append(reinterpret_cast<const char*>(seg.data() + 54u), seg.size() - 54u);
            }
            if ((flags & 0x01u) != 0u) saw_fin = true;
        }
        assert(saw_fin);
        assert(collected.find("200 OK") != std::string::npos);
        assert(collected.find(expected_substr) != std::string::npos);

        mac.push_rx(make_tcp_frame(kServerMac, kPeerMac, {192, 168, 4, 10}, cfg.ip, sport, 80u,
                                   static_cast<uint32_t>(101u + std::strlen(req)), srv_seq + 2u, 0x11u));
        stack.poll(70u);
        auto fin_ack = mac.pop_tx();
        assert(fin_ack[14u + 20u + 13u] == 0x10u);
    };

    check_http_get(50001u, "GET / HTTP/1.1\r\nHost: 192.168.4.1\r\n\r\n", "NexRT Pico2W");
    check_http_get(50002u, "GET /api/status.json HTTP/1.1\r\nHost: 192.168.4.1\r\n\r\n", "\"board\":\"pico2w\"");
    assert(stack.stats().tcp_connections == 2u);
    assert(stack.stats().http_responses == 2u);
}

void test_dhcp_client() {
    MockMac mac;
    pico2w::NetStack stack;
    pico2w::NetStack::Config cfg{};
    std::memcpy(cfg.mac, kServerMac, 6u);
    cfg.ip = {0, 0, 0, 0};
    cfg.dhcp_server = false;
    cfg.dhcp_client = true;
    assert(stack.initialize(mac.ops(), cfg));
    assert(!stack.dhcp_bound());

    // Poll triggers DHCPDISCOVER with 0.0.0.0 source IP.
    stack.poll(1000u);
    auto disc = mac.pop_tx();
    assert(disc[14u + 12u] == 0u && disc[14u + 13u] == 0u && disc[14u + 14u] == 0u && disc[14u + 15u] == 0u);
    const uint32_t xid = rd32be(disc.data() + 14u + 20u + 8u + 4u);
    assert(disc[14u + 20u + 8u + 242u] == 1u); // DHCPDISCOVER

    // Reply with DHCPOFFER -> expect DHCPREQUEST.
    mac.push_rx(make_dhcp_frame(kPeerMac, {10, 0, 0, 1}, {255, 255, 255, 255},
                                67u, 68u, 2u, xid, kServerMac, {10, 0, 0, 42}, 2u,
                                {10, 0, 0, 1}, {255, 255, 255, 0}, {10, 0, 0, 1}));
    stack.poll(1100u);
    auto req = mac.pop_tx();
    assert(req[14u + 20u + 8u + 242u] == 3u); // DHCPREQUEST

    // Reply with DHCPACK -> client binds IP.
    mac.push_rx(make_dhcp_frame(kPeerMac, {10, 0, 0, 1}, {255, 255, 255, 255},
                                67u, 68u, 2u, xid, kServerMac, {10, 0, 0, 42}, 5u,
                                {10, 0, 0, 1}, {255, 255, 255, 0}, {10, 0, 0, 1}));
    stack.poll(1200u);
    assert(stack.dhcp_bound());
    assert(stack.stats().dhcp_client_acks == 1u);
    assert((stack.ip() == pico2w::Ip4{10, 0, 0, 42}));
}

struct MockHci {
    std::vector<std::vector<uint8_t>> rx{};
    std::vector<std::vector<uint8_t>> tx{};
    bool led_state{false};
    int led_calls{0};

    static int read(void* ctx, uint8_t* buf, uint32_t max_len, uint32_t* out_len) {
        auto* h = static_cast<MockHci*>(ctx);
        if (h->rx.empty()) return -1;
        const auto& front = h->rx.front();
        if (front.size() > max_len) return -1;
        std::memcpy(buf, front.data(), front.size());
        *out_len = static_cast<uint32_t>(front.size());
        h->rx.erase(h->rx.begin());
        return 0;
    }
    static int write(void* ctx, uint8_t* buf, uint32_t len) {
        auto* h = static_cast<MockHci*>(ctx);
        h->tx.emplace_back(buf, buf + len);
        return 0;
    }
    void push_cmd_complete(uint16_t opcode, const std::vector<uint8_t>& extra = {}) {
        std::vector<uint8_t> ev = {0, 0, 0, 0x04u, 0x0Eu, static_cast<uint8_t>(4u + extra.size()), 1u,
                                   static_cast<uint8_t>(opcode & 0xFFu), static_cast<uint8_t>(opcode >> 8), 0u};
        ev.insert(ev.end(), extra.begin(), extra.end());
        rx.push_back(std::move(ev));
    }
    void push_att(uint16_t handle, const std::vector<uint8_t>& att) {
        std::vector<uint8_t> acl(12u + att.size(), 0u);
        acl[3] = 0x02u;
        wr16le(acl.data() + 4u, handle);
        wr16le(acl.data() + 6u, static_cast<uint16_t>(att.size() + 4u));
        wr16le(acl.data() + 8u, static_cast<uint16_t>(att.size()));
        wr16le(acl.data() + 10u, 0x0004u);
        std::memcpy(acl.data() + 12u, att.data(), att.size());
        rx.push_back(std::move(acl));
    }
    std::vector<uint8_t> pop_tx() {
        assert(!tx.empty());
        auto f = std::move(tx.front());
        tx.erase(tx.begin());
        return f;
    }
    pico2w::HciTransport ops() { return {this, &MockHci::read, &MockHci::write}; }
};

void ble_led_cb(void* ctx, bool on) {
    auto* h = static_cast<MockHci*>(ctx);
    h->led_state = on;
    ++h->led_calls;
}

size_t ble_tel_cb(void*, uint8_t* out, size_t cap) {
    const char msg[] = "tk=123 led=1";
    const size_t n = sizeof(msg) - 1u;
    assert(n <= cap);
    std::memcpy(out, msg, n);
    return n;
}

void test_ble_hci_and_gatt() {
    MockHci hci;
    pico2w::BleStack ble;
    assert(ble.initialize(hci.ops(), "NexRT-Pico2W", &ble_led_cb, &ble_tel_cb, &hci));

    const uint16_t init_ops[] = {0x0C03u, 0x1009u, 0x0C01u, 0x2001u, 0x2006u, 0x2008u, 0x2009u, 0x200Au};
    for (size_t i = 0; i < sizeof(init_ops) / sizeof(init_ops[0]); ++i) {
        auto cmd = hci.pop_tx();
        assert(cmd.size() >= 7u && cmd[3] == 0x01u);
        assert(rd16le(cmd.data() + 4u) == init_ops[i]);
        if (init_ops[i] == 0x1009u) {
            hci.push_cmd_complete(init_ops[i], {0x06, 0x05, 0x04, 0x03, 0x02, 0x01});
        } else {
            hci.push_cmd_complete(init_ops[i]);
        }
        ble.poll();
    }
    assert(ble.ready());
    assert(ble.advertising());
    assert(ble.bd_addr()[0] == 0x06u && ble.bd_addr()[5] == 0x01u);

    // LE Connection Complete event (subevent 0x01, handle 0x0040)
    hci.rx.push_back({0, 0, 0, 0x04u, 0x3Eu, 4u, 0x01u, 0x00u, 0x40u, 0x00u});
    ble.poll();
    assert(ble.connected());
    assert(!ble.advertising());
    assert(ble.stats().connections == 1u);

    // ATT Exchange MTU Req
    hci.push_att(0x0040u, {0x02u, 0xF7u, 0x00u});
    ble.poll();
    auto mtu_rsp = hci.pop_tx();
    assert(mtu_rsp[12] == 0x03u && rd16le(mtu_rsp.data() + 13u) == 67u);

    // ATT Primary Service Discovery (Read by Group Type)
    hci.push_att(0x0040u, {0x10u, 0x01u, 0x00u, 0xFFu, 0xFFu, 0x00u, 0x28u});
    ble.poll();
    auto svc_rsp = hci.pop_tx();
    assert(svc_rsp[12] == 0x11u && rd16le(svc_rsp.data() + 18u) == 0xFFE0u);

    // ATT Characteristic Discovery (Read by Type)
    hci.push_att(0x0040u, {0x08u, 0x11u, 0x00u, 0x15u, 0x00u, 0x03u, 0x28u});
    ble.poll();
    auto chr_rsp = hci.pop_tx();
    assert(chr_rsp[12] == 0x09u && rd16le(chr_rsp.data() + 17u) == 0x0013u && rd16le(chr_rsp.data() + 26u) == 0xFFE2u);

    // ATT Write Req on LED handle 0x0013 -> 1
    hci.push_att(0x0040u, {0x12u, 0x13u, 0x00u, 0x01u});
    ble.poll();
    auto wr_rsp = hci.pop_tx();
    assert(wr_rsp[12] == 0x13u);
    assert(hci.led_state && hci.led_calls == 1);

    // ATT Read Req on telemetry handle 0x0015
    hci.push_att(0x0040u, {0x0Au, 0x15u, 0x00u});
    ble.poll();
    auto rd_rsp = hci.pop_tx();
    assert(rd_rsp[12] == 0x0Bu);
    assert(std::memcmp(rd_rsp.data() + 13u, "tk=123 led=1", 12u) == 0);
    assert(ble.stats().gatt_reads == 1u && ble.stats().gatt_writes == 1u);

    // Disconnection Complete -> re-enables advertising
    hci.rx.push_back({0, 0, 0, 0x04u, 0x05u, 4u, 0x00u, 0x40u, 0x00u, 0x13u});
    ble.poll();
    assert(!ble.connected());
    assert(ble.advertising());
    auto adv_cmd = hci.pop_tx();
    assert(rd16le(adv_cmd.data() + 4u) == 0x200Au && adv_cmd[7] == 1u);
}

} // namespace

int main() {
    test_arp_icmp_dhcp_server_and_http();
    test_dhcp_client();
    test_ble_hci_and_gatt();
    return 0;
}
