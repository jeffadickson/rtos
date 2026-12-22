/** @file
 * @brief Portable zero-heap ESP-Hosted 12-byte framing bridge implementation.
 */
#include "esp_hosted_c6.hpp"

namespace esp32p4::hosted {

namespace {

inline void put_u16_le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline uint16_t get_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline void copy_bytes(uint8_t* dst, const uint8_t* src, size_t len) {
    for (size_t i = 0; i < len; ++i) dst[i] = src[i];
}

} // namespace

uint16_t payload_checksum(const uint8_t* data, size_t len) {
    uint32_t sum = 0u;
    for (size_t i = 0; i < len; ++i) sum += data[i];
    return static_cast<uint16_t>(sum & 0xFFFFu);
}

size_t EspHostedC6::encode_frame(IfType type, uint8_t if_num, uint16_t seq,
                                 const uint8_t* payload, size_t len,
                                 uint8_t* out, size_t cap) {
    if (!out || (!payload && len > 0u) || len > kMaxPayloadBytes || cap < kHeaderBytes + len) {
        return 0u;
    }
    out[0] = static_cast<uint8_t>((static_cast<uint8_t>(type) & 0x0Fu) | ((if_num & 0x0Fu) << 4));
    out[1] = 0u; // flags
    put_u16_le(out + 2, static_cast<uint16_t>(len));
    put_u16_le(out + 4, static_cast<uint16_t>(kHeaderBytes));
    put_u16_le(out + 6, 0u); // checksum placeholder
    put_u16_le(out + 8, seq);
    put_u16_le(out + 10, 0u); // reserved / packet_type
    if (len > 0u) copy_bytes(out + kHeaderBytes, payload, len);
    const uint16_t csum = payload_checksum(out, kHeaderBytes + len);
    put_u16_le(out + 6, csum);
    return kHeaderBytes + len;
}

bool EspHostedC6::decode_frame(const uint8_t* frame, size_t frame_len,
                               IfType& type, uint8_t& if_num, uint16_t& seq,
                               const uint8_t*& payload, size_t& payload_len,
                               bool& bad_checksum, bool& oversized) {
    bad_checksum = false;
    oversized = false;
    if (!frame || frame_len < kHeaderBytes) {
        oversized = (frame_len > kMaxFrameBytes);
        return false;
    }
    if (frame_len > kMaxFrameBytes) {
        oversized = true;
        return false;
    }
    const uint16_t len = get_u16_le(frame + 2);
    const uint16_t off = get_u16_le(frame + 4);
    const uint16_t expected_csum = get_u16_le(frame + 6);
    if (len > kMaxPayloadBytes || off < kHeaderBytes || static_cast<size_t>(off) + len > frame_len) {
        oversized = true;
        return false;
    }
    uint32_t sum = 0u;
    const size_t total = static_cast<size_t>(off) + len;
    for (size_t i = 0; i < total; ++i) {
        if (i == 6u || i == 7u) continue;
        sum += frame[i];
    }
    if (static_cast<uint16_t>(sum & 0xFFFFu) != expected_csum) {
        bad_checksum = true;
        return false;
    }
    type = static_cast<IfType>(frame[0] & 0x0Fu);
    if_num = static_cast<uint8_t>((frame[0] >> 4) & 0x0Fu);
    seq = get_u16_le(frame + 8);
    payload = frame + off;
    payload_len = len;
    return true;
}

bool EspHostedC6::initialize(BusTransport bus) {
    if (!bus.read || !bus.write) return false;
    bus_ = bus;
    stats_ = {};
    tx_seq_ = 0u;
    sta_rx_len_ = 0u;
    ap_rx_len_ = 0u;
    hci_rx_len_ = 0u;
    return true;
}

bool EspHostedC6::send_raw(IfType type, uint8_t if_num, const uint8_t* payload, size_t len) {
    if (!bus_.write) return false;
    const size_t total = encode_frame(type, if_num, tx_seq_, payload, len, tx_frame_, sizeof(tx_frame_));
    if (total == 0u) {
        stats_.tx_errors++;
        return false;
    }
    const int rc = bus_.write(bus_.context, tx_frame_, total);
    if (rc <= 0) {
        stats_.tx_errors++;
        return false;
    }
    tx_seq_ = static_cast<uint16_t>(tx_seq_ + 1u);
    if (type == IfType::sta) stats_.tx_sta++;
    else if (type == IfType::ap) stats_.tx_ap++;
    else if (type == IfType::hci) stats_.tx_hci++;
    return true;
}

unsigned EspHostedC6::poll(unsigned max_frames) {
    if (!bus_.read) return 0u;
    unsigned handled = 0u;
    for (unsigned i = 0; i < max_frames; ++i) {
        size_t got = 0u;
        const int rc = bus_.read(bus_.context, rx_frame_, sizeof(rx_frame_), &got);
        if (rc == 0) break;
        if (rc < 0 || got > sizeof(rx_frame_)) {
            stats_.rx_oversized++;
            continue;
        }
        IfType type = IfType::sta;
        uint8_t if_num = 0u;
        uint16_t seq = 0u;
        const uint8_t* payload = nullptr;
        size_t plen = 0u;
        bool bad_csum = false;
        bool oversized = false;
        if (!decode_frame(rx_frame_, got, type, if_num, seq, payload, plen, bad_csum, oversized)) {
            if (bad_csum) stats_.rx_bad_checksum++;
            else stats_.rx_oversized++;
            continue;
        }
        ++handled;
        switch (type) {
            case IfType::sta:
                if (sta_rx_len_ == 0u && plen <= sizeof(sta_rx_)) {
                    copy_bytes(sta_rx_, payload, plen);
                    sta_rx_len_ = plen;
                    stats_.rx_sta++;
                } else {
                    stats_.rx_dropped++;
                }
                break;
            case IfType::ap:
                if (ap_rx_len_ == 0u && plen <= sizeof(ap_rx_)) {
                    copy_bytes(ap_rx_, payload, plen);
                    ap_rx_len_ = plen;
                    stats_.rx_ap++;
                } else {
                    stats_.rx_dropped++;
                }
                break;
            case IfType::hci:
                if (hci_rx_len_ == 0u && plen <= sizeof(hci_rx_)) {
                    copy_bytes(hci_rx_, payload, plen);
                    hci_rx_len_ = plen;
                    stats_.rx_hci++;
                } else {
                    stats_.rx_dropped++;
                }
                break;
            case IfType::serial:
                stats_.rx_serial++;
                break;
            default:
                stats_.rx_dropped++;
                break;
        }
    }
    return handled;
}

rtos::net::Mac EspHostedC6::sta_mac() {
    rtos::net::Mac m{};
    m.context = this;
    m.receive = &EspHostedC6::sta_rx_cb;
    m.transmit = &EspHostedC6::sta_tx_cb;
    m.link_up = &EspHostedC6::sta_link_cb;
    return m;
}

rtos::net::Mac EspHostedC6::ap_mac() {
    rtos::net::Mac m{};
    m.context = this;
    m.receive = &EspHostedC6::ap_rx_cb;
    m.transmit = &EspHostedC6::ap_tx_cb;
    m.link_up = &EspHostedC6::ap_link_cb;
    return m;
}

pico2w::HciTransport EspHostedC6::hci_transport() {
    return {this, &EspHostedC6::hci_rx_cb, &EspHostedC6::hci_tx_cb};
}

bool EspHostedC6::sta_link_cb(void* ctx) { return static_cast<EspHostedC6*>(ctx)->sta_link_up_; }
bool EspHostedC6::ap_link_cb(void* ctx) { return static_cast<EspHostedC6*>(ctx)->ap_link_up_; }

rtos::net::Io EspHostedC6::sta_rx_cb(void* ctx, uint8_t* frame, size_t cap, size_t* len) {
    auto* self = static_cast<EspHostedC6*>(ctx);
    if (self->sta_rx_len_ == 0u) return rtos::net::Io::empty;
    if (self->sta_rx_len_ > cap) {
        self->sta_rx_len_ = 0u;
        return rtos::net::Io::error;
    }
    copy_bytes(frame, self->sta_rx_, self->sta_rx_len_);
    if (len) *len = self->sta_rx_len_;
    self->sta_rx_len_ = 0u;
    return rtos::net::Io::ok;
}

rtos::net::Io EspHostedC6::ap_rx_cb(void* ctx, uint8_t* frame, size_t cap, size_t* len) {
    auto* self = static_cast<EspHostedC6*>(ctx);
    if (self->ap_rx_len_ == 0u) return rtos::net::Io::empty;
    if (self->ap_rx_len_ > cap) {
        self->ap_rx_len_ = 0u;
        return rtos::net::Io::error;
    }
    copy_bytes(frame, self->ap_rx_, self->ap_rx_len_);
    if (len) *len = self->ap_rx_len_;
    self->ap_rx_len_ = 0u;
    return rtos::net::Io::ok;
}

rtos::net::Io EspHostedC6::sta_tx_cb(void* ctx, const uint8_t* frame, size_t len) {
    return static_cast<EspHostedC6*>(ctx)->send_raw(IfType::sta, 0u, frame, len)
        ? rtos::net::Io::ok : rtos::net::Io::error;
}

rtos::net::Io EspHostedC6::ap_tx_cb(void* ctx, const uint8_t* frame, size_t len) {
    return static_cast<EspHostedC6*>(ctx)->send_raw(IfType::ap, 0u, frame, len)
        ? rtos::net::Io::ok : rtos::net::Io::error;
}

int EspHostedC6::hci_rx_cb(void* ctx, uint8_t* buf, uint32_t max_len, uint32_t* out_len) {
    auto* self = static_cast<EspHostedC6*>(ctx);
    if (!buf || self->hci_rx_len_ == 0u || self->hci_rx_len_ + 3u > max_len) return -1;
    buf[0] = 0u;
    buf[1] = 0u;
    buf[2] = 0u;
    copy_bytes(buf + 3u, self->hci_rx_, self->hci_rx_len_);
    if (out_len) *out_len = static_cast<uint32_t>(self->hci_rx_len_ + 3u);
    self->hci_rx_len_ = 0u;
    return 0;
}

int EspHostedC6::hci_tx_cb(void* ctx, uint8_t* buf, uint32_t len) {
    auto* self = static_cast<EspHostedC6*>(ctx);
    if (!buf || len == 0u) return -1;
    if (len >= 4u && buf[0] == 0u && buf[1] == 0u && buf[2] == 0u) {
        return self->send_raw(IfType::hci, 0u, buf + 3u, len - 3u) ? 0 : -1;
    }
    return self->send_raw(IfType::hci, 0u, buf, len) ? 0 : -1;
}

} // namespace esp32p4::hosted
