#pragma once
/** @file
 * @brief Zero-heap bare-metal RP2350 USB 1.1 CDC-ACM console device driver.
 */
#include <stddef.h>
#include <stdint.h>

namespace pico2w {

class UsbCdc {
public:
    constexpr UsbCdc() = default;
    void init();
    void poll();
    bool configured() const { return configured_; }
    size_t write(const uint8_t* data, size_t len);
    int read_byte();

private:
    static constexpr size_t kTxCap = 1024u;
    static constexpr size_t kRxCap = 512u;
    uint8_t tx_buf_[kTxCap]{};
    uint8_t rx_buf_[kRxCap]{};
    size_t tx_head_{0u}, tx_tail_{0u};
    size_t rx_head_{0u}, rx_tail_{0u};
    uint8_t dev_addr_{0u};
    bool set_addr_pending_{false};
    bool configured_{false};
    uint8_t ep0_in_pid_{1u};
    uint8_t ep2_in_pid_{0u};
    uint8_t ep2_out_pid_{0u};
    bool ep2_in_busy_{false};
    uint8_t line_coding_[7]{0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08}; // 115200 8N1
    const uint8_t* ep0_send_ptr_{nullptr};
    size_t ep0_send_rem_{0u};

    void bus_reset();
    void handle_setup();
    void ep0_send_next();
    void ep0_send(const uint8_t* data, size_t len, uint16_t wLength);
    void ep0_zlp();
    void arm_ep2_out();
    void pump_ep2_in();
};

UsbCdc& usb_cdc();

} // namespace pico2w
