/** @file
 * @brief Zero-heap Cyw43Radio implementation bridging cyw43_ll + cybt_shared_bus
 *        to NexRT's rtos::net::Mac and pico2w::BleStack HciTransport.
 */
#include "cyw43_radio.hpp"
#include "rp2350_hw.hpp"

extern "C" {
#include "cyw43_btbus.h"
#include "cyw43_configport.h"
#include "cyw43_country.h"
}

namespace pico2w {

namespace {
size_t str_len(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}
} // namespace

bool Cyw43Radio::init() {
    cyw43_ll_init(&ll_, this);
    cyw43_hal_generate_laa_mac(0, mac_);
    if (cyw43_ll_bus_init(&ll_, mac_) != 0) {
        ready_ = false;
        return false;
    }
    (void)cyw43_ll_wifi_get_mac(&ll_, mac_);
    if (cyw43_ll_wifi_on(&ll_, CYW43_COUNTRY_WORLDWIDE) != 0) {
        ready_ = false;
        return false;
    }
    ready_ = true;
    // Initialize shared-bus Bluetooth HCI patch/transport.
    bt_ready_ = (cyw43_btbus_init(&ll_) == 0);
    return true;
}

bool Cyw43Radio::led_set(bool on) {
    if (!ready_) return false;
    const int ret = cyw43_ll_gpio_set(&ll_, CYW43_WL_GPIO_LED_PIN, on);
    if (ret == 0) led_on_ = on;
    return ret == 0;
}

bool Cyw43Radio::start_ap(const char* ssid, const char* password, uint32_t channel) {
    if (!ready_ || !ssid) return false;
    const size_t slen = str_len(ssid);
    const size_t plen = str_len(password);
    const uint32_t auth = (plen >= 8u) ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN;
    if (cyw43_ll_wifi_ap_init(&ll_, slen, reinterpret_cast<const uint8_t*>(ssid),
                              auth, plen, reinterpret_cast<const uint8_t*>(password ? password : ""),
                              channel) != 0) {
        return false;
    }
    if (cyw43_ll_wifi_ap_set_up(&ll_, true) != 0) return false;
    ap_mode_ = true;
    link_up_ = true;
    active_itf_ = CYW43_ITF_AP;
    return true;
}

bool Cyw43Radio::join_sta(const char* ssid, const char* password) {
    if (!ready_ || !ssid) return false;
    const size_t slen = str_len(ssid);
    const size_t plen = str_len(password);
    const uint32_t auth = (plen > 0u) ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN;
    ap_mode_ = false;
    link_up_ = false;
    active_itf_ = CYW43_ITF_STA;
    return cyw43_ll_wifi_join(&ll_, slen, reinterpret_cast<const uint8_t*>(ssid),
                              plen, reinterpret_cast<const uint8_t*>(password ? password : ""),
                              auth, nullptr, 0u) == 0;
}

bool Cyw43Radio::start_scan() {
    if (!ready_) return false;
    scan_count_ = 0u;
    cyw43_wifi_scan_options_t opts{};
    return cyw43_ll_wifi_scan(&ll_, &opts) == 0;
}

void Cyw43Radio::poll() {
    if (!ready_) return;
    if (cyw43_ll_has_work(&ll_)) {
        cyw43_ll_process_packets(&ll_);
    }
}

rtos::net::Mac Cyw43Radio::net_mac() {
    return {this, &Cyw43Radio::mac_receive, &Cyw43Radio::mac_transmit, &Cyw43Radio::mac_link_up};
}

int Cyw43Radio::bt_read(uint8_t* buf, uint32_t max_len, uint32_t* out_len) {
    if (!ready_ || !bt_ready_) {
        if (out_len) *out_len = 0u;
        return -CYW43_EIO;
    }
    return cyw43_btbus_read(buf, max_len, out_len);
}

int Cyw43Radio::bt_write(uint8_t* buf, uint32_t len) {
    if (!ready_ || !bt_ready_) return -CYW43_EIO;
    return cyw43_btbus_write(buf, len);
}

void Cyw43Radio::on_ethernet(int, size_t len, const uint8_t* buf) {
    if (!buf || len == 0u || len > rtos::net::frame_capacity) return;
    const size_t next = (rx_head_ + 1u) % kRxSlots;
    if (next == rx_tail_) return; // Drop newest on static ring overflow.
    auto& slot = rx_ring_[rx_head_];
    slot.length = static_cast<uint16_t>(len);
    for (size_t i = 0; i < len; ++i) slot.data[i] = buf[i];
    rx_head_ = next;
}

void Cyw43Radio::on_async_event(const cyw43_async_event_t* ev) {
    if (!ev) return;
    if (ev->event_type == CYW43_EV_LINK && !ap_mode_) {
        link_up_ = ((ev->flags & 1u) != 0u);
    } else if (ev->event_type == CYW43_EV_JOIN && !ap_mode_ && ev->status == 0u) {
        link_up_ = true;
    } else if (ev->event_type == CYW43_EV_ESCAN_RESULT && ev->status == 8u) {
        if (scan_count_ < kMaxScanResults) {
            auto& dst = scan_results_[scan_count_++];
            const auto& src = ev->u.scan_result;
            const size_t n = (src.ssid_len < 32u) ? src.ssid_len : 32u;
            for (size_t i = 0; i < n; ++i) dst.ssid[i] = static_cast<char>(src.ssid[i]);
            dst.ssid[n] = '\0';
            for (size_t i = 0; i < 6u; ++i) dst.bssid[i] = src.bssid[i];
            dst.rssi = src.rssi;
            dst.channel = static_cast<uint8_t>(src.channel);
            dst.auth = src.auth_mode;
        }
    }
}

rtos::net::Io Cyw43Radio::mac_receive(void* ctx, uint8_t* dst, size_t cap, size_t* out_len) {
    auto& self = *static_cast<Cyw43Radio*>(ctx);
    if (self.rx_head_ == self.rx_tail_) return rtos::net::Io::empty;
    const auto& slot = self.rx_ring_[self.rx_tail_];
    if (slot.length > cap) {
        self.rx_tail_ = (self.rx_tail_ + 1u) % kRxSlots;
        return rtos::net::Io::error;
    }
    for (size_t i = 0; i < slot.length; ++i) dst[i] = slot.data[i];
    *out_len = slot.length;
    self.rx_tail_ = (self.rx_tail_ + 1u) % kRxSlots;
    return rtos::net::Io::ok;
}

rtos::net::Io Cyw43Radio::mac_transmit(void* ctx, const uint8_t* src, size_t len) {
    auto& self = *static_cast<Cyw43Radio*>(ctx);
    if (!self.ready_) return rtos::net::Io::error;
    const int ret = cyw43_ll_send_ethernet(&self.ll_, self.active_itf_, len, src);
    return (ret == 0) ? rtos::net::Io::ok : rtos::net::Io::busy;
}

bool Cyw43Radio::mac_link_up(void* ctx) {
    return static_cast<Cyw43Radio*>(ctx)->link_up_;
}

} // namespace pico2w

extern "C" {

int cyw43_cb_read_host_interrupt_pin(void*) {
    return pico2w::gpio_get(CYW43_PIN_WL_HOST_WAKE) ? 1 : 0;
}

void cyw43_cb_ensure_awake(void*) {}

void cyw43_cb_process_async_event(void* cb_data, const cyw43_async_event_t* ev) {
    if (cb_data) static_cast<pico2w::Cyw43Radio*>(cb_data)->on_async_event(ev);
}

void cyw43_cb_process_ethernet(void* cb_data, int itf, size_t len, const uint8_t* buf) {
    if (cb_data) static_cast<pico2w::Cyw43Radio*>(cb_data)->on_ethernet(itf, len, buf);
}

} // extern "C"
