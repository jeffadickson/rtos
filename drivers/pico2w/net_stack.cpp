/** @file
 * @brief Portable zero-heap static IPv4/ARP/ICMP/DHCP/TCP/HTTP implementation.
 */
#include "net_stack.hpp"

namespace pico2w {

namespace {

inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]); }
inline uint32_t rd32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline void wr16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}
inline void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}
inline void copy_bytes(uint8_t* d, const uint8_t* s, size_t n) {
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}
inline void zero_bytes(uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; ++i) d[i] = 0u;
}
inline bool mac_eq(const uint8_t a[6], const uint8_t b[6]) {
    for (size_t i = 0; i < 6u; ++i) if (a[i] != b[i]) return false;
    return true;
}

constexpr uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr uint8_t kDhcpMagic[4]    = {99, 130, 83, 99};

constexpr uint8_t kTcpFin = 0x01u;
constexpr uint8_t kTcpSyn = 0x02u;
constexpr uint8_t kTcpRst = 0x04u;
constexpr uint8_t kTcpPsh = 0x08u;
constexpr uint8_t kTcpAck = 0x10u;

} // namespace

uint16_t NetStack::inet_checksum(const uint8_t* data, size_t len, uint32_t init) {
    uint32_t sum = init;
    size_t i = 0;
    while (i + 1u < len) {
        sum += rd16(data + i);
        i += 2u;
    }
    if (i < len) sum += uint32_t(data[i]) << 8;
    while ((sum >> 16) != 0u) sum = (sum & 0xFFFFu) + (sum >> 16);
    return static_cast<uint16_t>(~sum & 0xFFFFu);
}

bool NetStack::initialize(rtos::net::Mac mac_driver, const Config& cfg) {
    cfg_ = cfg;
    stats_ = {};
    dhcp_bound_ = cfg.dhcp_server;
    dhcp_last_ms_ = 0u;
    for (auto& a : arp_) a = {};
    for (auto& l : leases_) l = {};
    for (auto& t : tcp_) t.state = TcpState::closed;
    return eth_.initialize(mac_driver, &NetStack::eth_input, this);
}

void NetStack::set_ip(Ip4 ip, Ip4 mask, Ip4 gw) {
    cfg_.ip = ip;
    cfg_.netmask = mask;
    cfg_.gateway = gw;
}

bool NetStack::eth_input(void* ctx, const uint8_t* frame, size_t len) {
    return static_cast<NetStack*>(ctx)->on_frame(frame, len);
}

void NetStack::poll(uint64_t now_ms) {
    (void)eth_.poll(8u);
    if (cfg_.dhcp_client && !dhcp_bound_ && eth_.link_up()) {
        if (dhcp_last_ms_ == 0u || (now_ms - dhcp_last_ms_) >= 2000u) {
            dhcp_last_ms_ = now_ms ? now_ms : 1u;
            send_dhcp_discover();
        }
    }
    for (auto& s : tcp_) {
        if (s.state == TcpState::established && s.http.state() == rtos::web::State::responding) {
            s.tx_len = 0u;
            const auto res = s.http.pump(&NetStack::tcp_http_write, &s, sizeof(s.tx_accum));
            if (s.tx_len > 0u) {
                send_tcp_seg(s, kTcpAck | kTcpPsh, s.tx_accum, s.tx_len);
                s.local_seq += static_cast<uint32_t>(s.tx_len);
            }
            if (res == rtos::static_storage::Result::ok && s.http.state() == rtos::web::State::done) {
                ++stats_.http_responses;
                send_tcp_seg(s, kTcpAck | kTcpFin, nullptr, 0u);
                s.local_seq += 1u;
                s.state = TcpState::fin_wait;
                s.sent_fin = true;
            }
        }
    }
}

bool NetStack::on_frame(const uint8_t* frame, size_t len) {
    if (!frame || len < 14u) return false;
    const uint16_t ethertype = rd16(frame + 12u);
    if (ethertype == 0x0806u) {
        handle_arp(frame, len);
        return true;
    }
    if (ethertype == 0x0800u) {
        handle_ipv4(frame, len, 0u);
        return true;
    }
    return false;
}

void NetStack::arp_learn(Ip4 ip, const uint8_t mac[6]) {
    if (ip.is_zero()) return;
    for (auto& e : arp_) {
        if (e.valid && e.ip == ip) { copy_bytes(e.mac, mac, 6u); return; }
    }
    for (auto& e : arp_) {
        if (!e.valid) { e.valid = true; e.ip = ip; copy_bytes(e.mac, mac, 6u); return; }
    }
    arp_[0].ip = ip;
    copy_bytes(arp_[0].mac, mac, 6u);
}

bool NetStack::arp_lookup(Ip4 ip, uint8_t out_mac[6]) const {
    for (const auto& e : arp_) {
        if (e.valid && e.ip == ip) { copy_bytes(out_mac, e.mac, 6u); return true; }
    }
    return false;
}

void NetStack::handle_arp(const uint8_t* frame, size_t len) {
    if (len < 42u) return;
    const uint16_t htype = rd16(frame + 14u);
    const uint16_t ptype = rd16(frame + 16u);
    const uint16_t op    = rd16(frame + 20u);
    if (htype != 1u || ptype != 0x0800u || frame[18] != 6u || frame[19] != 4u) return;

    Ip4 spa{frame[28], frame[29], frame[30], frame[31]};
    Ip4 tpa{frame[38], frame[39], frame[40], frame[41]};
    arp_learn(spa, frame + 22u);

    if (op == 1u && !cfg_.ip.is_zero() && tpa == cfg_.ip) {
        copy_bytes(tx_frame_ + 0u, frame + 22u, 6u);
        copy_bytes(tx_frame_ + 6u, cfg_.mac, 6u);
        wr16(tx_frame_ + 12u, 0x0806u);
        wr16(tx_frame_ + 14u, 1u);
        wr16(tx_frame_ + 16u, 0x0800u);
        tx_frame_[18] = 6u;
        tx_frame_[19] = 4u;
        wr16(tx_frame_ + 20u, 2u); // ARP reply.
        copy_bytes(tx_frame_ + 22u, cfg_.mac, 6u);
        copy_bytes(tx_frame_ + 28u, cfg_.ip.b, 4u);
        copy_bytes(tx_frame_ + 32u, frame + 22u, 6u);
        copy_bytes(tx_frame_ + 38u, spa.b, 4u);
        if (eth_.send(tx_frame_, 42u) == rtos::net::Io::ok) ++stats_.arp_replies;
    }
}

void NetStack::handle_ipv4(const uint8_t* frame, size_t len, uint64_t now_ms) {
    if (len < 34u) return;
    const uint8_t* ip = frame + 14u;
    const size_t ihl = static_cast<size_t>((ip[0] & 0x0Fu) * 4u);
    if ((ip[0] >> 4) != 4u || ihl < 20u || 14u + ihl > len) return;
    const size_t total = rd16(ip + 2u);
    if (total < ihl || 14u + total > len) return;

    Ip4 src_ip{ip[12], ip[13], ip[14], ip[15]};
    Ip4 dst_ip{ip[16], ip[17], ip[18], ip[19]};
    arp_learn(src_ip, frame + 6u);

    const uint8_t proto = ip[9];
    const bool bcast = (dst_ip.b[0] == 255u && dst_ip.b[1] == 255u && dst_ip.b[2] == 255u && dst_ip.b[3] == 255u);
    if (proto == 17u) {
        handle_udp(frame, ip, ihl, total);
        return;
    }
    if (!bcast && (cfg_.ip.is_zero() || !(dst_ip == cfg_.ip))) return;
    if (proto == 1u) handle_icmp(frame, ip, ihl, total);
    else if (proto == 6u) handle_tcp(frame, ip, ihl, total, now_ms);
}

void NetStack::send_eth_ipv4(const uint8_t dst_mac[6], Ip4 dst_ip, uint8_t proto,
                             const uint8_t* payload, size_t payload_len, Ip4 src_ip_override) {
    const size_t total = 20u + payload_len;
    if (14u + total > sizeof(tx_frame_)) return;
    copy_bytes(tx_frame_ + 0u, dst_mac, 6u);
    copy_bytes(tx_frame_ + 6u, cfg_.mac, 6u);
    wr16(tx_frame_ + 12u, 0x0800u);

    uint8_t* ip = tx_frame_ + 14u;
    ip[0] = 0x45u;
    ip[1] = 0u;
    wr16(ip + 2u, static_cast<uint16_t>(total));
    wr16(ip + 4u, 0u);
    wr16(ip + 6u, 0x4000u);
    ip[8] = 64u;
    ip[9] = proto;
    wr16(ip + 10u, 0u);
    const Ip4 sip = src_ip_override.is_zero() && !cfg_.dhcp_client ? cfg_.ip
                    : (src_ip_override.b[0] == 0xFFu ? Ip4{0, 0, 0, 0} : (src_ip_override.is_zero() ? cfg_.ip : src_ip_override));
    copy_bytes(ip + 12u, sip.b, 4u);
    copy_bytes(ip + 16u, dst_ip.b, 4u);
    wr16(ip + 10u, inet_checksum(ip, 20u));
    if (payload && payload_len > 0u) copy_bytes(ip + 20u, payload, payload_len);
    (void)eth_.send(tx_frame_, 14u + total);
}

void NetStack::handle_icmp(const uint8_t* eth_hdr, const uint8_t* ip, size_t ihl, size_t ip_total) {
    if (ip_total < ihl + 8u) return;
    const uint8_t* icmp = ip + ihl;
    const size_t icmp_len = ip_total - ihl;
    if (icmp[0] != 8u || icmp[1] != 0u || icmp_len > 1400u) return; // Echo Request only.

    uint8_t reply[1400]{};
    copy_bytes(reply, icmp, icmp_len);
    reply[0] = 0u; // Echo Reply.
    wr16(reply + 2u, 0u);
    wr16(reply + 2u, inet_checksum(reply, icmp_len));
    Ip4 src_ip{ip[12], ip[13], ip[14], ip[15]};
    send_eth_ipv4(eth_hdr + 6u, src_ip, 1u, reply, icmp_len);
    ++stats_.icmp_replies;
}

void NetStack::handle_udp(const uint8_t*, const uint8_t* ip, size_t ihl, size_t ip_total) {
    if (ip_total < ihl + 8u) return;
    const uint8_t* udp = ip + ihl;
    const uint16_t src_port = rd16(udp + 0u);
    const uint16_t dst_port = rd16(udp + 2u);
    const uint16_t udp_len  = rd16(udp + 4u);
    if (udp_len < 8u || ihl + udp_len > ip_total) return;
    const uint8_t* body = udp + 8u;
    const size_t body_len = udp_len - 8u;
    if (body_len < 240u) return;

    if (cfg_.dhcp_server && dst_port == 67u && src_port == 68u) {
        handle_dhcp_server(body + 28u, body, body_len);
    } else if (cfg_.dhcp_client && dst_port == 68u && src_port == 67u) {
        handle_dhcp_client(body, body_len);
    }
}

void NetStack::handle_dhcp_server(const uint8_t* chaddr, const uint8_t* dhcp, size_t len) {
    if (dhcp[0] != 1u) return; // BOOTREQUEST only.
    for (size_t i = 0; i < 4u; ++i) if (dhcp[236u + i] != kDhcpMagic[i]) return;

    uint8_t msg_type = 0u;
    size_t pos = 240u;
    while (pos < len && dhcp[pos] != 255u) {
        if (dhcp[pos] == 0u) { ++pos; continue; }
        if (pos + 1u >= len) break;
        const uint8_t opt = dhcp[pos];
        const uint8_t olen = dhcp[pos + 1u];
        if (pos + 2u + olen > len) break;
        if (opt == 53u && olen == 1u) msg_type = dhcp[pos + 2u];
        pos += 2u + olen;
    }
    if (msg_type != 1u && msg_type != 3u) return; // DISCOVER or REQUEST.

    // Find or allocate lease in 192.168.4.10..25.
    Ip4 offer{};
    for (auto& l : leases_) {
        if (l.used && mac_eq(l.mac, chaddr)) { offer = l.ip; break; }
    }
    if (offer.is_zero()) {
        for (size_t i = 0; i < kDhcpLeases; ++i) {
            if (!leases_[i].used) {
                leases_[i].used = true;
                copy_bytes(leases_[i].mac, chaddr, 6u);
                leases_[i].ip = Ip4{cfg_.ip.b[0], cfg_.ip.b[1], cfg_.ip.b[2], static_cast<uint8_t>(10u + i)};
                offer = leases_[i].ip;
                break;
            }
        }
    }
    if (offer.is_zero()) return;

    uint8_t pkt[8u + 300u]{};
    // UDP header
    wr16(pkt + 0u, 67u);
    wr16(pkt + 2u, 68u);
    wr16(pkt + 4u, sizeof(pkt));
    uint8_t* d = pkt + 8u;
    d[0] = 2u; d[1] = 1u; d[2] = 6u;
    copy_bytes(d + 4u, dhcp + 4u, 4u);   // xid
    copy_bytes(d + 16u, offer.b, 4u);    // yiaddr
    copy_bytes(d + 20u, cfg_.ip.b, 4u);  // siaddr
    copy_bytes(d + 28u, chaddr, 6u);     // chaddr
    copy_bytes(d + 236u, kDhcpMagic, 4u);
    size_t o = 240u;
    d[o++] = 53u; d[o++] = 1u; d[o++] = (msg_type == 1u) ? 2u : 5u; // OFFER or ACK.
    d[o++] = 54u; d[o++] = 4u; copy_bytes(d + o, cfg_.ip.b, 4u); o += 4u;
    d[o++] = 51u; d[o++] = 4u; wr32(d + o, 3600u); o += 4u;
    d[o++] = 1u;  d[o++] = 4u; copy_bytes(d + o, cfg_.netmask.b, 4u); o += 4u;
    d[o++] = 3u;  d[o++] = 4u; copy_bytes(d + o, cfg_.gateway.b, 4u); o += 4u;
    d[o++] = 255u;

    if (msg_type == 3u) ++stats_.dhcp_leases_issued;
    send_eth_ipv4(kBroadcastMac, Ip4{255, 255, 255, 255}, 17u, pkt, sizeof(pkt), cfg_.ip);
}

void NetStack::send_dhcp_discover() {
    uint8_t pkt[8u + 300u]{};
    wr16(pkt + 0u, 68u);
    wr16(pkt + 2u, 67u);
    wr16(pkt + 4u, sizeof(pkt));
    uint8_t* d = pkt + 8u;
    d[0] = 1u; d[1] = 1u; d[2] = 6u;
    wr32(d + 4u, dhcp_xid_);
    wr16(d + 10u, 0x8000u); // Broadcast flag.
    copy_bytes(d + 28u, cfg_.mac, 6u);
    copy_bytes(d + 236u, kDhcpMagic, 4u);
    size_t o = 240u;
    d[o++] = 53u; d[o++] = 1u; d[o++] = 1u; // DHCPDISCOVER
    d[o++] = 55u; d[o++] = 2u; d[o++] = 1u; d[o++] = 3u;
    d[o++] = 255u;
    send_eth_ipv4(kBroadcastMac, Ip4{255, 255, 255, 255}, 17u, pkt, sizeof(pkt), Ip4{0xFF, 0, 0, 0});
}

void NetStack::send_dhcp_request(Ip4 offered_ip, Ip4 server_ip) {
    uint8_t pkt[8u + 300u]{};
    wr16(pkt + 0u, 68u);
    wr16(pkt + 2u, 67u);
    wr16(pkt + 4u, sizeof(pkt));
    uint8_t* d = pkt + 8u;
    d[0] = 1u; d[1] = 1u; d[2] = 6u;
    wr32(d + 4u, dhcp_xid_);
    wr16(d + 10u, 0x8000u);
    copy_bytes(d + 28u, cfg_.mac, 6u);
    copy_bytes(d + 236u, kDhcpMagic, 4u);
    size_t o = 240u;
    d[o++] = 53u; d[o++] = 1u; d[o++] = 3u; // DHCPREQUEST
    d[o++] = 50u; d[o++] = 4u; copy_bytes(d + o, offered_ip.b, 4u); o += 4u;
    d[o++] = 54u; d[o++] = 4u; copy_bytes(d + o, server_ip.b, 4u); o += 4u;
    d[o++] = 255u;
    send_eth_ipv4(kBroadcastMac, Ip4{255, 255, 255, 255}, 17u, pkt, sizeof(pkt), Ip4{0xFF, 0, 0, 0});
}

void NetStack::handle_dhcp_client(const uint8_t* dhcp, size_t len) {
    if (dhcp[0] != 2u || rd32(dhcp + 4u) != dhcp_xid_) return;
    for (size_t i = 0; i < 4u; ++i) if (dhcp[236u + i] != kDhcpMagic[i]) return;
    Ip4 yiaddr{dhcp[16], dhcp[17], dhcp[18], dhcp[19]};
    Ip4 server_ip{}, mask{255, 255, 255, 0}, gw{};
    uint8_t msg_type = 0u;
    size_t pos = 240u;
    while (pos < len && dhcp[pos] != 255u) {
        if (dhcp[pos] == 0u) { ++pos; continue; }
        if (pos + 1u >= len) break;
        const uint8_t opt = dhcp[pos];
        const uint8_t olen = dhcp[pos + 1u];
        if (pos + 2u + olen > len) break;
        if (opt == 53u && olen == 1u) msg_type = dhcp[pos + 2u];
        else if (opt == 54u && olen == 4u) copy_bytes(server_ip.b, dhcp + pos + 2u, 4u);
        else if (opt == 1u && olen == 4u) copy_bytes(mask.b, dhcp + pos + 2u, 4u);
        else if (opt == 3u && olen == 4u) copy_bytes(gw.b, dhcp + pos + 2u, 4u);
        pos += 2u + olen;
    }
    if (msg_type == 2u && !yiaddr.is_zero()) {
        send_dhcp_request(yiaddr, server_ip);
    } else if (msg_type == 5u && !yiaddr.is_zero()) {
        set_ip(yiaddr, mask, gw);
        dhcp_bound_ = true;
        ++stats_.dhcp_client_acks;
    }
}

int NetStack::tcp_http_write(void* ctx, const uint8_t* data, size_t len) {
    auto& s = *static_cast<TcpSlot*>(ctx);
    const size_t space = sizeof(s.tx_accum) - s.tx_len;
    const size_t n = (len < space) ? len : space;
    copy_bytes(s.tx_accum + s.tx_len, data, n);
    s.tx_len += n;
    return static_cast<int>(n);
}

void NetStack::send_tcp_seg(TcpSlot& s, uint8_t flags, const uint8_t* payload, size_t len) {
    uint8_t seg[20u + 512u]{};
    if (len > 512u) len = 512u;
    wr16(seg + 0u, 80u);
    wr16(seg + 2u, s.peer_port);
    wr32(seg + 4u, s.local_seq);
    wr32(seg + 8u, s.peer_seq);
    seg[12] = 0x50u; // 20-byte header.
    seg[13] = flags;
    wr16(seg + 14u, 1024u);
    if (payload && len > 0u) copy_bytes(seg + 20u, payload, len);

    const size_t tcp_len = 20u + len;
    uint8_t pseudo[12]{};
    copy_bytes(pseudo + 0u, cfg_.ip.b, 4u);
    copy_bytes(pseudo + 4u, s.peer_ip.b, 4u);
    pseudo[9] = 6u;
    wr16(pseudo + 10u, static_cast<uint16_t>(tcp_len));
    uint32_t sum = 0u;
    for (size_t i = 0; i < 12u; i += 2u) sum += rd16(pseudo + i);
    wr16(seg + 16u, inet_checksum(seg, tcp_len, sum));

    send_eth_ipv4(s.peer_mac, s.peer_ip, 6u, seg, tcp_len);
}

void NetStack::handle_tcp(const uint8_t* eth_hdr, const uint8_t* ip, size_t ihl, size_t ip_total, uint64_t now_ms) {
    if (ip_total < ihl + 20u) return;
    const uint8_t* tcp = ip + ihl;
    const size_t tcp_hdr_len = static_cast<size_t>((tcp[12] >> 4) * 4u);
    if (tcp_hdr_len < 20u || ihl + tcp_hdr_len > ip_total) return;
    const uint16_t src_port = rd16(tcp + 0u);
    const uint16_t dst_port = rd16(tcp + 2u);
    const uint32_t seq      = rd32(tcp + 4u);
    const uint8_t  flags    = tcp[13];
    const uint8_t* data     = tcp + tcp_hdr_len;
    const size_t   data_len = ip_total - ihl - tcp_hdr_len;

    if (dst_port != 80u) return;
    Ip4 src_ip{ip[12], ip[13], ip[14], ip[15]};

    TcpSlot* slot = nullptr;
    for (auto& s : tcp_) {
        if (s.state != TcpState::closed && s.peer_port == src_port && s.peer_ip == src_ip) {
            slot = &s;
            break;
        }
    }

    if ((flags & kTcpRst) != 0u) {
        if (slot) slot->state = TcpState::closed;
        return;
    }

    if ((flags & kTcpSyn) != 0u && !slot) {
        for (auto& s : tcp_) {
            if (s.state == TcpState::closed) { slot = &s; break; }
        }
        if (!slot) return;
        zero_bytes(slot->status_buf, sizeof(slot->status_buf));
        size_t acount = 0u;
        if (cfg_.static_assets) {
            for (size_t i = 0; i < cfg_.static_asset_count && acount < 3u; ++i) {
                slot->assets[acount++] = cfg_.static_assets[i];
            }
        }
        if (cfg_.status_json && acount < 4u) {
            const auto jb = cfg_.status_json(cfg_.status_ctx, slot->status_buf, sizeof(slot->status_buf));
            slot->assets[acount++] = {"/api/status.json", "application/json", jb};
        }
        slot->state = TcpState::established;
        copy_bytes(slot->peer_mac, eth_hdr + 6u, 6u);
        slot->peer_ip = src_ip;
        slot->peer_port = src_port;
        slot->local_seq = 0x10000000u + stats_.tcp_connections * 0x1000u;
        slot->peer_seq = seq + 1u;
        slot->sent_fin = false;
        (void)slot->http.initialize(slot->assets, acount, now_ms, 5000u);
        ++stats_.tcp_connections;
        send_tcp_seg(*slot, kTcpSyn | kTcpAck, nullptr, 0u);
        slot->local_seq += 1u;
        return;
    }

    if (!slot) return;

    if (data_len > 0u && slot->state == TcpState::established) {
        slot->peer_seq += static_cast<uint32_t>(data_len);
        size_t consumed = 0u;
        (void)slot->http.feed(rtos::static_storage::Bytes{data, data_len}, consumed);
        send_tcp_seg(*slot, kTcpAck, nullptr, 0u);
    }

    if ((flags & kTcpFin) != 0u) {
        slot->peer_seq += 1u;
        send_tcp_seg(*slot, kTcpAck, nullptr, 0u);
        slot->state = TcpState::closed;
    }
}

} // namespace pico2w
