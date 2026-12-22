/** @file
 * @brief Host unit test for ESP32-P4 + ESP32-C6 zero-heap ESP-Hosted bridge.
 *
 * Verifies STA/AP Ethernet encapsulation and decapsulation, BLE HCI framing,
 * bad-checksum and oversized-frame rejection, and end-to-end loopback with
 * pico2w::NetStack (ARP reply) and pico2w::BleStack (HCI Reset command).
 */
#include "esp_hosted_c6.hpp"
#include "net_stack.hpp"
#include "ble_stack.hpp"
#include <assert.h>
#include <stdint.h>
#include <string.h>

namespace {

using namespace esp32p4::hosted;

struct LoopBus {
    uint8_t rx_q[4][kMaxFrameBytes]{};
    size_t rx_len[4]{};
    size_t rx_head{0u};
    size_t rx_tail{0u};
    size_t rx_count{0u};

    uint8_t last_tx[kMaxFrameBytes]{};
    size_t last_tx_len{0u};
    uint32_t tx_frames{0u};
    bool reply_hci_reset{false};

    void push_rx(const uint8_t* frame, size_t len) {
        assert(rx_count < 4u);
        memcpy(rx_q[rx_tail], frame, len);
        rx_len[rx_tail] = len;
        rx_tail = (rx_tail + 1u) & 3u;
        ++rx_count;
    }

    static int bus_read(void* ctx, uint8_t* buf, size_t max_len, size_t* out_len) {
        auto* b = static_cast<LoopBus*>(ctx);
        if (b->rx_count == 0u) return 0;
        const size_t n = b->rx_len[b->rx_head];
        if (n > max_len) {
            b->rx_head = (b->rx_head + 1u) & 3u;
            --b->rx_count;
            return -1;
        }
        memcpy(buf, b->rx_q[b->rx_head], n);
        if (out_len) *out_len = n;
        b->rx_head = (b->rx_head + 1u) & 3u;
        --b->rx_count;
        return 1;
    }

    static int bus_write(void* ctx, const uint8_t* buf, size_t len) {
        auto* b = static_cast<LoopBus*>(ctx);
        if (len > sizeof(b->last_tx)) return -1;
        memcpy(b->last_tx, buf, len);
        b->last_tx_len = len;
        ++b->tx_frames;
        if (b->reply_hci_reset && len >= kHeaderBytes + 4u && (buf[0] & 0x0Fu) == static_cast<uint8_t>(IfType::hci)) {
            static constexpr uint8_t kCmdComplete[7] = {0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
            uint8_t ev_frame[kHeaderBytes + sizeof(kCmdComplete)]{};
            const size_t en = EspHostedC6::encode_frame(
                IfType::hci, 0u, 1u, kCmdComplete, sizeof(kCmdComplete), ev_frame, sizeof(ev_frame));
            assert(en > 0u);
            b->push_rx(ev_frame, en);
        }
        return static_cast<int>(len);
    }
};

} // namespace

int main() {
    static LoopBus bus;
    static EspHostedC6 hosted;
    assert(hosted.initialize({&bus, &LoopBus::bus_read, &LoopBus::bus_write}));

    // 1. STA/AP encap/decap round-trip.
    const uint8_t ap_payload[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01};
    uint8_t enc[kHeaderBytes + 16]{};
    const size_t elen = EspHostedC6::encode_frame(IfType::ap, 0u, 7u, ap_payload, sizeof(ap_payload), enc, sizeof(enc));
    assert(elen == kHeaderBytes + sizeof(ap_payload));
    bus.push_rx(enc, elen);
    assert(hosted.poll(2u) == 1u);
    auto ap_mac = hosted.ap_mac();
    uint8_t rx_buf[64]{};
    size_t rx_len = 0u;
    assert(ap_mac.receive(ap_mac.context, rx_buf, sizeof(rx_buf), &rx_len) == rtos::net::Io::ok);
    assert(rx_len == sizeof(ap_payload));
    assert(memcmp(rx_buf, ap_payload, sizeof(ap_payload)) == 0);
    assert(ap_mac.transmit(ap_mac.context, ap_payload, sizeof(ap_payload)) == rtos::net::Io::ok);
    assert((bus.last_tx[0] & 0x0Fu) == static_cast<uint8_t>(IfType::ap));

    // 2. Bad-checksum rejection.
    uint8_t bad_csum[kHeaderBytes + 6]{};
    memcpy(bad_csum, enc, elen);
    bad_csum[kHeaderBytes] ^= 0xFFu;
    bus.push_rx(bad_csum, elen);
    assert(hosted.poll(2u) == 0u);
    assert(hosted.stats().rx_bad_checksum == 1u);

    // 3. Oversized header length rejection.
    uint8_t bad_len[kHeaderBytes + 4]{};
    bad_len[0] = static_cast<uint8_t>(IfType::sta);
    bad_len[2] = 0xFFu;
    bad_len[3] = 0xFFu;
    bad_len[4] = static_cast<uint8_t>(kHeaderBytes);
    bus.push_rx(bad_len, sizeof(bad_len));
    assert(hosted.poll(2u) == 0u);
    assert(hosted.stats().rx_oversized == 1u);

    // 4. End-to-end NetStack ARP reply over STA interface.
    static pico2w::NetStack net;
    pico2w::NetStack::Config ncfg{};
    ncfg.mac[0] = 0x02u; ncfg.mac[1] = 0xE4u; ncfg.mac[5] = 0xC6u;
    ncfg.ip = {192, 168, 4, 1};
    ncfg.netmask = {255, 255, 255, 0};
    ncfg.gateway = {192, 168, 4, 1};
    assert(net.initialize(hosted.sta_mac(), ncfg));

    static constexpr uint8_t kArpReq[42] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 0x08,0x06,
        0x00,0x01, 0x08,0x00, 0x06,0x04, 0x00,0x01,
        0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 192,168,4,2,
        0x00,0x00,0x00,0x00,0x00,0x00, 192,168,4,1
    };
    uint8_t arp_frame[kHeaderBytes + sizeof(kArpReq)]{};
    const size_t arp_enc = EspHostedC6::encode_frame(
        IfType::sta, 0u, 2u, kArpReq, sizeof(kArpReq), arp_frame, sizeof(arp_frame));
    assert(arp_enc > 0u);
    bus.push_rx(arp_frame, arp_enc);
    assert(hosted.poll(2u) == 1u);
    net.poll(100u);
    assert(net.stats().arp_replies == 1u);
    assert(hosted.stats().tx_sta == 1u);

    // 5. End-to-end BleStack HCI Reset over HCI interface.
    bus.reply_hci_reset = true;
    static pico2w::BleStack ble;
    bool led_state = false;
    assert(ble.initialize(
        hosted.hci_transport(), "NexRT-ESP32P4",
        [](void* ctx, bool on) { *static_cast<bool*>(ctx) = on; },
        nullptr, &led_state));
    hosted.poll(2u);
    ble.poll();
    assert(ble.stats().cmds_sent >= 2u);
    assert(ble.stats().events_rx >= 1u);
    assert(hosted.stats().tx_hci >= 2u);
    assert(hosted.stats().rx_hci >= 1u);
    return 0;
}
