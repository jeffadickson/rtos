#pragma once
/** @file
 * @brief Portable zero-heap BLE 5.x HCI + Advertising + GATT Peripheral Server.
 *
 * Rides on an abstract HciTransport (CYW43439 shared gSPI on Pico 2 W, mock
 * loopback in host unit tests). Provides device name "NexRT-Pico2W", LED write
 * characteristic (handle 0x0013), and telemetry read characteristic (handle 0x0015).
 */
#include <stddef.h>
#include <stdint.h>

namespace pico2w {

struct HciTransport {
    void* context{};
    int (*read)(void* ctx, uint8_t* buf, uint32_t max_len, uint32_t* out_len){};
    int (*write)(void* ctx, uint8_t* buf, uint32_t len){};
};

using BleLedCallback = void (*)(void* ctx, bool on);
using BleTelemetryCallback = size_t (*)(void* ctx, uint8_t* out, size_t cap);

class BleStack {
public:
    enum class InitState : uint8_t {
        idle, reset, read_bd_addr, set_event_mask, le_set_event_mask,
        set_adv_params, set_adv_data, set_scan_rsp, enable_adv, ready, failed
    };

    struct Stats {
        uint32_t cmds_sent{};
        uint32_t events_rx{};
        uint32_t connections{};
        uint32_t gatt_reads{};
        uint32_t gatt_writes{};
    };

    constexpr BleStack() = default;
    BleStack(const BleStack&) = delete;
    BleStack& operator=(const BleStack&) = delete;

    bool initialize(HciTransport transport, const char* device_name,
                    BleLedCallback led_cb, BleTelemetryCallback tel_cb, void* cb_ctx);
    void poll();
    bool set_advertising(bool enabled);

    InitState state() const { return state_; }
    bool ready() const { return state_ == InitState::ready; }
    bool advertising() const { return advertising_; }
    bool connected() const { return conn_handle_ != 0xFFFFu; }
    const uint8_t* bd_addr() const { return bd_addr_; }
    Stats stats() const { return stats_; }

private:
    HciTransport tx_{};
    char name_[20]{"NexRT-Pico2W"};
    size_t name_len_{12u};
    BleLedCallback led_cb_{nullptr};
    BleTelemetryCallback tel_cb_{nullptr};
    void* cb_ctx_{nullptr};
    InitState state_{InitState::idle};
    bool waiting_cmd_complete_{false};
    bool advertising_{false};
    uint16_t conn_handle_{0xFFFFu};
    uint16_t pending_opcode_{0u};
    uint8_t bd_addr_[6]{};
    Stats stats_{};
    __attribute__((aligned(4))) uint8_t hci_buf_[280]{};

    bool send_cmd(uint16_t opcode, const uint8_t* params, uint8_t plen);
    bool send_acl_att(uint16_t handle, const uint8_t* att, size_t len);
    void advance_init();
    void handle_event(const uint8_t* ev, uint32_t len);
    void handle_acl(const uint8_t* acl, uint32_t len);
    void handle_att(uint16_t handle, const uint8_t* att, size_t len);
};

} // namespace pico2w
