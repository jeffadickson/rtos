#pragma once
/** @file
 * @brief Portable zero-heap ESP-Hosted bridge for ESP32-P4 + ESP32-C6 Wi-Fi 6 / BLE 5.4.
 *
 * Implements the 12-byte esp_payload_header framing (STA=0, AP=1, SERIAL=2, HCI=3)
 * with 16-bit additive checksums and sequence numbers over an abstract SDIO/SPI
 * BusTransport. Exposes rtos::net::Mac adapters and pico2w::HciTransport with zero
 * heap allocation and zero dynamic constructors.
 */
#include "rtos_ethernet.hpp"
#include "ble_stack.hpp"
#include <stddef.h>
#include <stdint.h>

namespace esp32p4::hosted {

enum class IfType : uint8_t {
    sta    = 0u,
    ap     = 1u,
    serial = 2u,
    hci    = 3u,
};

constexpr size_t kHeaderBytes = 12u;
constexpr size_t kMaxPayloadBytes = 1520u;
constexpr size_t kMaxFrameBytes = kHeaderBytes + kMaxPayloadBytes;
constexpr size_t kMaxHciBytes = 280u;

struct BusTransport {
    void* context{};
    int (*read)(void* ctx, uint8_t* buf, size_t max_len, size_t* out_len){};
    int (*write)(void* ctx, const uint8_t* buf, size_t len){};
};

struct Stats {
    uint32_t tx_sta{};
    uint32_t tx_ap{};
    uint32_t tx_hci{};
    uint32_t tx_errors{};
    uint32_t rx_sta{};
    uint32_t rx_ap{};
    uint32_t rx_hci{};
    uint32_t rx_serial{};
    uint32_t rx_bad_checksum{};
    uint32_t rx_oversized{};
    uint32_t rx_dropped{};
};

/// Compute the ESP-Hosted 16-bit additive byte checksum across a header/payload frame.
uint16_t payload_checksum(const uint8_t* data, size_t len);

class EspHostedC6 {
public:
    constexpr EspHostedC6() = default;
    EspHostedC6(const EspHostedC6&) = delete;
    EspHostedC6& operator=(const EspHostedC6&) = delete;

    bool initialize(BusTransport bus);
    /// Pump up to max_frames from the underlying SDIO/SPI transport.
    unsigned poll(unsigned max_frames = 4u);

    void set_link_up(bool sta_up, bool ap_up) {
        sta_link_up_ = sta_up;
        ap_link_up_ = ap_up;
    }

    rtos::net::Mac sta_mac();
    rtos::net::Mac ap_mac();
    pico2w::HciTransport hci_transport();

    bool send_raw(IfType type, uint8_t if_num, const uint8_t* payload, size_t len);
    Stats stats() const { return stats_; }

    /// Encode a 12-byte esp_payload_header + payload into out (exposed for tests).
    static size_t encode_frame(IfType type, uint8_t if_num, uint16_t seq,
                               const uint8_t* payload, size_t len,
                               uint8_t* out, size_t cap);

    /// Decode and validate a 12-byte esp_payload_header + payload frame.
    static bool decode_frame(const uint8_t* frame, size_t frame_len,
                             IfType& type, uint8_t& if_num, uint16_t& seq,
                             const uint8_t*& payload, size_t& payload_len,
                             bool& bad_checksum, bool& oversized);

private:
    BusTransport bus_{};
    Stats stats_{};
    uint16_t tx_seq_{0u};
    bool sta_link_up_{true};
    bool ap_link_up_{true};

    uint8_t tx_frame_[kMaxFrameBytes]{};
    uint8_t rx_frame_[kMaxFrameBytes]{};

    uint8_t sta_rx_[kMaxPayloadBytes]{};
    size_t sta_rx_len_{0u};

    uint8_t ap_rx_[kMaxPayloadBytes]{};
    size_t ap_rx_len_{0u};

    uint8_t hci_rx_[kMaxHciBytes]{};
    size_t hci_rx_len_{0u};

    static bool sta_link_cb(void* ctx);
    static bool ap_link_cb(void* ctx);
    static rtos::net::Io sta_rx_cb(void* ctx, uint8_t* frame, size_t cap, size_t* len);
    static rtos::net::Io ap_rx_cb(void* ctx, uint8_t* frame, size_t cap, size_t* len);
    static rtos::net::Io sta_tx_cb(void* ctx, const uint8_t* frame, size_t len);
    static rtos::net::Io ap_tx_cb(void* ctx, const uint8_t* frame, size_t len);
    static int hci_rx_cb(void* ctx, uint8_t* buf, uint32_t max_len, uint32_t* out_len);
    static int hci_tx_cb(void* ctx, uint8_t* buf, uint32_t len);
};

} // namespace esp32p4::hosted
