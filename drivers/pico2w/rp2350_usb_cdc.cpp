/** @file
 * @brief Zero-heap bare-metal RP2350 USB 1.1 CDC-ACM console implementation.
 */
#include "rp2350_usb_cdc.hpp"
#include "rp2350_regs.hpp"

namespace pico2w {

namespace {

constexpr uint32_t kEp1InCtrlOff  = 0x008u;
constexpr uint32_t kEp2InCtrlOff  = 0x010u;
constexpr uint32_t kEp2OutCtrlOff = 0x014u;
constexpr uint32_t kEp0InBufCtrl  = 0x080u;
constexpr uint32_t kEp0OutBufCtrl = 0x084u;
constexpr uint32_t kEp2InBufCtrl  = 0x090u;
constexpr uint32_t kEp2OutBufCtrl = 0x094u;

constexpr uint32_t kEp0BufOff     = 0x100u;
constexpr uint32_t kEp1InBufOff   = 0x180u;
constexpr uint32_t kEp2InBufOff   = 0x1C0u;
constexpr uint32_t kEp2OutBufOff  = 0x200u;

constexpr uint32_t kBufFull       = 1u << 15;
constexpr uint32_t kBufLast       = 1u << 14;
constexpr uint32_t kBufPid1       = 1u << 13;
constexpr uint32_t kBufAvail      = 1u << 10;

constexpr uint8_t kDevDesc[18] = {
    18, 0x01, 0x00, 0x02, 0x02, 0x00, 0x00, 64,
    0x8A, 0x2E, 0x0A, 0x00, // VID 0x2E8A, PID 0x000A (RP CDC)
    0x00, 0x01, 1, 2, 3, 1
};

constexpr uint8_t kCfgDesc[67] = {
    // Configuration (9)
    9, 0x02, 67, 0, 2, 1, 0, 0x80, 250,
    // Interface 0: CDC Communication (9)
    9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
    // CDC Header (5)
    5, 0x24, 0x00, 0x10, 0x01,
    // CDC Call Management (5)
    5, 0x24, 0x01, 0x00, 1,
    // CDC ACM (4)
    4, 0x24, 0x02, 0x02,
    // CDC Union (5)
    5, 0x24, 0x06, 0, 1,
    // EP1 IN Interrupt (7)
    7, 0x05, 0x81, 0x03, 16, 0, 16,
    // Interface 1: CDC Data (9)
    9, 0x04, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
    // EP2 OUT Bulk (7)
    7, 0x05, 0x02, 0x02, 64, 0, 0,
    // EP2 IN Bulk (7)
    7, 0x05, 0x82, 0x02, 64, 0, 0
};

constexpr uint8_t kStrLang[4] = {4, 0x03, 0x09, 0x04};
const char kStrMfg[] = "NexRT";
const char kStrProd[] = "NexRT Pico 2 W";
const char kStrSer[] = "NRP2W-0001";

static UsbCdc g_usb_cdc{};

inline volatile uint8_t* dpram_bytes(uint32_t off) {
    return reinterpret_cast<volatile uint8_t*>(rp2350::kUsbDpramBase + off);
}
inline volatile uint32_t& dpram32(uint32_t off) {
    return *reinterpret_cast<volatile uint32_t*>(rp2350::kUsbDpramBase + off);
}

size_t build_str_desc(uint8_t* out, const char* ascii) {
    size_t n = 0;
    while (ascii[n] && n < 30u) {
        out[2 + n * 2] = static_cast<uint8_t>(ascii[n]);
        out[3 + n * 2] = 0u;
        ++n;
    }
    const size_t len = 2 + n * 2;
    out[0] = static_cast<uint8_t>(len);
    out[1] = 0x03u;
    return len;
}

} // namespace

UsbCdc& usb_cdc() { return g_usb_cdc; }

void UsbCdc::init() {
    rp2350::reg_set(rp2350::kResetsReset, rp2350::kResetUsbCtrl);
    rp2350::reg_clr(rp2350::kResetsReset, rp2350::kResetUsbCtrl);
    while ((rp2350::reg32(rp2350::kResetsDone) & rp2350::kResetUsbCtrl) == 0u) {}

    for (uint32_t off = 0; off < 4096u; off += 4u) dpram32(off) = 0u;

    rp2350::reg32(rp2350::kUsbMuxing) = (1u << 0) | (1u << 3); // TO_PHY | SOFTCON.
    rp2350::reg32(rp2350::kUsbPwr) = (1u << 2) | (1u << 3);    // VBUS_DETECT | OVERRIDE_EN.
    // Writing CONTROLLER_EN (bit 0) clears RP2350's PHY_ISO (bit 2).
    rp2350::reg32(rp2350::kUsbMainCtrl) = 1u;
    rp2350::reg32(rp2350::kUsbSieCtrl) = (1u << 16) | (1u << 29); // PULLUP_EN | EP0_INT_1BUF.
}

void UsbCdc::bus_reset() {
    dev_addr_ = 0u;
    set_addr_pending_ = false;
    configured_ = false;
    ep2_in_busy_ = false;
    ep0_send_ptr_ = nullptr;
    ep0_send_rem_ = 0u;
    ep2_in_pid_ = 0u;
    ep2_out_pid_ = 0u;
    rp2350::reg32(rp2350::kUsbAddrEndp) = 0u;
    rp2350::reg_clr(rp2350::kUsbSieStatus, 1u << 19); // W1C BUS_RESET.
}

void UsbCdc::ep0_send(const uint8_t* data, size_t len, uint16_t wLength) {
    ep0_send_ptr_ = data;
    ep0_send_rem_ = (len < wLength) ? len : wLength;
    ep0_in_pid_ = 1u;
    ep0_send_next();
}

void UsbCdc::ep0_send_next() {
    const size_t chunk = (ep0_send_rem_ > 64u) ? 64u : ep0_send_rem_;
    auto* dst = dpram_bytes(kEp0BufOff);
    for (size_t i = 0; i < chunk; ++i) dst[i] = ep0_send_ptr_[i];
    ep0_send_ptr_ += chunk;
    ep0_send_rem_ -= chunk;
    const uint32_t pid = ep0_in_pid_ ? kBufPid1 : 0u;
    ep0_in_pid_ ^= 1u;
    dpram32(kEp0InBufCtrl) = static_cast<uint32_t>(chunk) | kBufFull | kBufLast | pid | kBufAvail;
}

void UsbCdc::ep0_zlp() {
    ep0_send_ptr_ = nullptr;
    ep0_send_rem_ = 0u;
    dpram32(kEp0InBufCtrl) = kBufFull | kBufLast | kBufPid1 | kBufAvail;
}

void UsbCdc::arm_ep2_out() {
    const uint32_t pid = ep2_out_pid_ ? kBufPid1 : 0u;
    ep2_out_pid_ ^= 1u;
    dpram32(kEp2OutBufCtrl) = 64u | kBufLast | pid | kBufAvail;
}

void UsbCdc::pump_ep2_in() {
    if (!configured_ || ep2_in_busy_ || tx_head_ == tx_tail_) return;
    size_t n = 0u;
    auto* dst = dpram_bytes(kEp2InBufOff);
    while (n < 64u && tx_head_ != tx_tail_) {
        dst[n++] = tx_buf_[tx_tail_];
        tx_tail_ = (tx_tail_ + 1u) % kTxCap;
    }
    const uint32_t pid = ep2_in_pid_ ? kBufPid1 : 0u;
    ep2_in_pid_ ^= 1u;
    ep2_in_busy_ = true;
    dpram32(kEp2InBufCtrl) = static_cast<uint32_t>(n) | kBufFull | kBufLast | pid | kBufAvail;
}

void UsbCdc::handle_setup() {
    const auto* req = dpram_bytes(0x000u);
    const uint8_t bmReqType = req[0];
    const uint8_t bRequest  = req[1];
    const uint16_t wValue   = static_cast<uint16_t>(req[2] | (req[3] << 8));
    const uint16_t wLength  = static_cast<uint16_t>(req[6] | (req[7] << 8));

    rp2350::reg_clr(rp2350::kUsbSieStatus, 1u << 17); // W1C SETUP_REC.

    if ((bmReqType & 0x60u) == 0x00u) { // Standard request
        if (bRequest == 0x06u) { // GET_DESCRIPTOR
            const uint8_t dtype = static_cast<uint8_t>(wValue >> 8);
            const uint8_t didx  = static_cast<uint8_t>(wValue & 0xFFu);
            static uint8_t str_tmp[64];
            if (dtype == 0x01u) {
                ep0_send(kDevDesc, sizeof(kDevDesc), wLength);
                return;
            }
            if (dtype == 0x02u) {
                ep0_send(kCfgDesc, sizeof(kCfgDesc), wLength);
                return;
            }
            if (dtype == 0x03u) {
                if (didx == 0u) { ep0_send(kStrLang, sizeof(kStrLang), wLength); return; }
                if (didx == 1u) { ep0_send(str_tmp, build_str_desc(str_tmp, kStrMfg), wLength); return; }
                if (didx == 2u) { ep0_send(str_tmp, build_str_desc(str_tmp, kStrProd), wLength); return; }
                if (didx == 3u) { ep0_send(str_tmp, build_str_desc(str_tmp, kStrSer), wLength); return; }
            }
        } else if (bRequest == 0x05u) { // SET_ADDRESS
            dev_addr_ = static_cast<uint8_t>(wValue & 0x7Fu);
            set_addr_pending_ = true;
            ep0_zlp();
            return;
        } else if (bRequest == 0x09u) { // SET_CONFIGURATION
            configured_ = (wValue != 0u);
            if (configured_) {
                dpram32(kEp1InCtrlOff)  = (1u << 31) | (1u << 29) | (3u << 26) | kEp1InBufOff;
                dpram32(kEp2InCtrlOff)  = (1u << 31) | (1u << 29) | (2u << 26) | kEp2InBufOff;
                dpram32(kEp2OutCtrlOff) = (1u << 31) | (1u << 29) | (2u << 26) | kEp2OutBufOff;
                ep2_in_pid_ = 0u;
                ep2_out_pid_ = 0u;
                ep2_in_busy_ = false;
                arm_ep2_out();
            }
            ep0_zlp();
            return;
        }
    } else if ((bmReqType & 0x60u) == 0x20u) { // CDC class request
        if (bRequest == 0x21u) { // GET_LINE_CODING
            ep0_send(line_coding_, sizeof(line_coding_), wLength);
            return;
        }
        // SET_LINE_CODING (0x20) or SET_CONTROL_LINE_STATE (0x22)
        if (bRequest == 0x20u && wLength > 0u) {
            dpram32(kEp0OutBufCtrl) = 7u | kBufLast | kBufPid1 | kBufAvail;
        }
        ep0_zlp();
        return;
    }

    // Unknown request: stall EP0.
    rp2350::reg32(rp2350::kUsbEpStallArm) = 0x3u;
    dpram32(kEp0InBufCtrl) = 1u << 11;
}

void UsbCdc::poll() {
    const uint32_t sie = rp2350::reg32(rp2350::kUsbSieStatus);
    if ((sie & (1u << 19)) != 0u) bus_reset();
    if ((sie & (1u << 17)) != 0u) handle_setup();

    const uint32_t bs = rp2350::reg32(rp2350::kUsbBuffStatus);
    if ((bs & (1u << 0)) != 0u) { // EP0 IN
        rp2350::reg_clr(rp2350::kUsbBuffStatus, 1u << 0);
        if (set_addr_pending_) {
            rp2350::reg32(rp2350::kUsbAddrEndp) = dev_addr_;
            set_addr_pending_ = false;
        } else if (ep0_send_rem_ > 0u) {
            ep0_send_next();
        } else {
            dpram32(kEp0OutBufCtrl) = 64u | kBufLast | kBufPid1 | kBufAvail;
        }
    }
    if ((bs & (1u << 1)) != 0u) { // EP0 OUT
        rp2350::reg_clr(rp2350::kUsbBuffStatus, 1u << 1);
    }
    if ((bs & (1u << 4)) != 0u) { // EP2 IN done
        rp2350::reg_clr(rp2350::kUsbBuffStatus, 1u << 4);
        ep2_in_busy_ = false;
    }
    if ((bs & (1u << 5)) != 0u) { // EP2 OUT received
        rp2350::reg_clr(rp2350::kUsbBuffStatus, 1u << 5);
        const uint32_t len = dpram32(kEp2OutBufCtrl) & 0x3FFu;
        const auto* src = dpram_bytes(kEp2OutBufOff);
        for (uint32_t i = 0; i < len; ++i) {
            const size_t next = (rx_head_ + 1u) % kRxCap;
            if (next != rx_tail_) {
                rx_buf_[rx_head_] = src[i];
                rx_head_ = next;
            }
        }
        arm_ep2_out();
    }
    pump_ep2_in();
}

size_t UsbCdc::write(const uint8_t* data, size_t len) {
    size_t written = 0u;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') {
            const size_t next = (tx_head_ + 1u) % kTxCap;
            if (next != tx_tail_) {
                tx_buf_[tx_head_] = '\r';
                tx_head_ = next;
            }
        }
        const size_t next = (tx_head_ + 1u) % kTxCap;
        if (next == tx_tail_) break;
        tx_buf_[tx_head_] = data[i];
        tx_head_ = next;
        ++written;
    }
    pump_ep2_in();
    return written;
}

int UsbCdc::read_byte() {
    if (rx_head_ == rx_tail_) return -1;
    const uint8_t ch = rx_buf_[rx_tail_];
    rx_tail_ = (rx_tail_ + 1u) % kRxCap;
    return static_cast<int>(ch);
}

} // namespace pico2w
