#pragma once
/** @file
 * @brief Static zero-heap wrapper around cyw43_ll_t + cybt_shared_bus for Pico 2 W.
 *
 * Exposes rtos::net::Mac for NexRT's Ethernet adapter (4 x 1536 B static RX ring),
 * Wi-Fi AP/STA/scan control, WL_GPIO0 onboard LED, and BLE HCI-over-gSPI transport.
 */
#include "rtos_ethernet.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" {
#include "cyw43_ll.h"
}

namespace pico2w {

class Cyw43Radio {
public:
    static constexpr size_t kRxSlots = 4u;
    static constexpr size_t kMaxScanResults = 8u;

    struct ScanEntry {
        char ssid[33]{};
        uint8_t bssid[6]{};
        int16_t rssi{0};
        uint8_t channel{0};
        uint8_t auth{0};
    };

    constexpr Cyw43Radio() = default;
    Cyw43Radio(const Cyw43Radio&) = delete;
    Cyw43Radio& operator=(const Cyw43Radio&) = delete;

    /// Power up CYW43439, load Wi-Fi+BT firmware/CLM/NVRAM from Flash, init BT shared bus.
    bool init();
    bool initialized() const { return ready_; }
    bool bt_ready() const { return bt_ready_; }
    bool link_up() const { return link_up_; }
    bool ap_mode() const { return ap_mode_; }
    const uint8_t* mac_address() const { return mac_; }

    /// Toggle onboard Pico 2 W LED (routed via CYW43 WL_GPIO0).
    bool led_set(bool on);
    bool led_get() const { return led_on_; }

    /// Wi-Fi SoftAP, STA join, and active scan.
    bool start_ap(const char* ssid, const char* password, uint32_t channel = 6u);
    bool join_sta(const char* ssid, const char* password);
    bool start_scan();
    size_t scan_count() const { return scan_count_; }
    const ScanEntry& scan_entry(size_t i) const { return scan_results_[i]; }

    /// Pump incoming CYW43 Wi-Fi/event packets (call from the single owning radio thread).
    void poll();

    /// Zero-heap rtos::net::Mac adapter wired into rtos::net::Ethernet.
    rtos::net::Mac net_mac();

    /// Shared-bus BLE HCI transport hooks (wired into pico2w::BleStack).
    int bt_read(uint8_t* buf, uint32_t max_len, uint32_t* out_len);
    int bt_write(uint8_t* buf, uint32_t len);

    // Internal callbacks invoked by C hooks in cyw43_radio.cpp.
    void on_ethernet(int itf, size_t len, const uint8_t* buf);
    void on_async_event(const cyw43_async_event_t* ev);

private:
    struct RxSlot {
        uint16_t length{};
        uint8_t data[rtos::net::frame_capacity]{};
    };

    cyw43_ll_t ll_{};
    uint8_t mac_[6]{};
    bool ready_{false};
    bool bt_ready_{false};
    bool link_up_{false};
    bool ap_mode_{false};
    bool led_on_{false};
    int active_itf_{0};

    RxSlot rx_ring_[kRxSlots]{};
    size_t rx_head_{0u}, rx_tail_{0u};
    ScanEntry scan_results_[kMaxScanResults]{};
    size_t scan_count_{0u};

    static rtos::net::Io mac_receive(void* ctx, uint8_t* dst, size_t cap, size_t* out_len);
    static rtos::net::Io mac_transmit(void* ctx, const uint8_t* src, size_t len);
    static bool mac_link_up(void* ctx);
};

} // namespace pico2w
