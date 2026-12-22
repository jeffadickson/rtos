/** @file
 * @brief Portable zero-heap BLE 5.x HCI + Advertising + ATT/GATT server implementation.
 *
 * GATT Database (custom NexRT Telemetry & LED Service):
 *   0x0010: Primary Service 0x1800 (GAP)
 *   0x0011: Primary Service 0xFFE0 (NexRT Control/Telemetry)
 *   0x0012: Characteristic Declaration (LED, Read|Write, value handle 0x0013, UUID 0xFFE1)
 *   0x0013: LED State Value (1 byte: 0/1)
 *   0x0014: Characteristic Declaration (Telemetry, Read, value handle 0x0015, UUID 0xFFE2)
 *   0x0015: Telemetry UTF-8 Value (up to 64 bytes)
 */
#include "ble_stack.hpp"

namespace pico2w {

namespace {

inline void wr16le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>(v >> 8);
}
inline uint16_t rd16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8));
}

constexpr uint16_t kOpReset         = 0x0C03u;
constexpr uint16_t kOpSetEventMask  = 0x0C01u;
constexpr uint16_t kOpReadBdAddr    = 0x1009u;
constexpr uint16_t kOpLeEventMask   = 0x2001u;
constexpr uint16_t kOpLeAdvParams   = 0x2006u;
constexpr uint16_t kOpLeAdvData     = 0x2008u;
constexpr uint16_t kOpLeScanRsp     = 0x2009u;
constexpr uint16_t kOpLeAdvEnable   = 0x200Au;

} // namespace

bool BleStack::initialize(HciTransport transport, const char* device_name,
                          BleLedCallback led_cb, BleTelemetryCallback tel_cb, void* cb_ctx) {
    if (!transport.read || !transport.write) return false;
    tx_ = transport;
    led_cb_ = led_cb;
    tel_cb_ = tel_cb;
    cb_ctx_ = cb_ctx;
    stats_ = {};
    conn_handle_ = 0xFFFFu;
    advertising_ = false;
    waiting_cmd_complete_ = false;
    if (device_name) {
        size_t n = 0;
        while (device_name[n] && n < sizeof(name_) - 1u) {
            name_[n] = device_name[n];
            ++n;
        }
        name_[n] = '\0';
        name_len_ = n;
    }
    state_ = InitState::reset;
    advance_init();
    return true;
}

bool BleStack::send_cmd(uint16_t opcode, const uint8_t* params, uint8_t plen) {
    // CYW43 shared bus expects 4-byte pre-header [0,0,0,pkt_type] before H4 HCI packet.
    hci_buf_[0] = 0u;
    hci_buf_[1] = 0u;
    hci_buf_[2] = 0u;
    hci_buf_[3] = 0x01u; // HCI Command packet type.
    wr16le(hci_buf_ + 4u, opcode);
    hci_buf_[6] = plen;
    for (uint8_t i = 0; i < plen; ++i) hci_buf_[7u + i] = params[i];
    const uint32_t total = 7u + plen;
    if (tx_.write(tx_.context, hci_buf_, total) != 0) {
        state_ = InitState::failed;
        return false;
    }
    pending_opcode_ = opcode;
    waiting_cmd_complete_ = true;
    ++stats_.cmds_sent;
    return true;
}

bool BleStack::send_acl_att(uint16_t handle, const uint8_t* att, size_t len) {
    if (len + 12u > sizeof(hci_buf_)) return false;
    hci_buf_[0] = 0u;
    hci_buf_[1] = 0u;
    hci_buf_[2] = 0u;
    hci_buf_[3] = 0x02u; // HCI ACL Data packet.
    wr16le(hci_buf_ + 4u, static_cast<uint16_t>(handle & 0x0FFFu));
    wr16le(hci_buf_ + 6u, static_cast<uint16_t>(len + 4u));
    wr16le(hci_buf_ + 8u, static_cast<uint16_t>(len));
    wr16le(hci_buf_ + 10u, 0x0004u); // Fixed L2CAP ATT CID.
    for (size_t i = 0; i < len; ++i) hci_buf_[12u + i] = att[i];
    return tx_.write(tx_.context, hci_buf_, static_cast<uint32_t>(len + 12u)) == 0;
}

bool BleStack::set_advertising(bool enabled) {
    if (state_ != InitState::ready) return false;
    const uint8_t en = enabled ? 1u : 0u;
    advertising_ = enabled;
    return send_cmd(kOpLeAdvEnable, &en, 1u);
}

void BleStack::advance_init() {
    switch (state_) {
        case InitState::reset:
            send_cmd(kOpReset, nullptr, 0u);
            break;
        case InitState::read_bd_addr:
            send_cmd(kOpReadBdAddr, nullptr, 0u);
            break;
        case InitState::set_event_mask: {
            const uint8_t mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
            send_cmd(kOpSetEventMask, mask, 8u);
            break;
        }
        case InitState::le_set_event_mask: {
            const uint8_t mask[8] = {0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            send_cmd(kOpLeEventMask, mask, 8u);
            break;
        }
        case InitState::set_adv_params: {
            uint8_t p[15]{};
            wr16le(p + 0u, 0x00A0u); // 100 ms min interval
            wr16le(p + 2u, 0x0100u); // 160 ms max interval
            p[4] = 0x00u;            // ADV_IND connectable undirected
            p[13] = 0x07u;           // All 3 advertising channels
            send_cmd(kOpLeAdvParams, p, 15u);
            break;
        }
        case InitState::set_adv_data: {
            uint8_t ad[32]{};
            size_t o = 1u;
            ad[o++] = 2u; ad[o++] = 0x01u; ad[o++] = 0x06u; // Flags: LE General Discoverable, BR/EDR not supported
            ad[o++] = static_cast<uint8_t>(name_len_ + 1u);
            ad[o++] = 0x09u; // Complete Local Name
            for (size_t i = 0; i < name_len_; ++i) ad[o++] = static_cast<uint8_t>(name_[i]);
            ad[0] = static_cast<uint8_t>(o - 1u);
            send_cmd(kOpLeAdvData, ad, 32u);
            break;
        }
        case InitState::set_scan_rsp: {
            uint8_t sr[32]{};
            sr[0] = 6u;
            sr[1] = 5u; sr[2] = 0xFFu; // Manufacturer Specific Data: "NXR"
            sr[3] = 0xFFu; sr[4] = 0xFFu; sr[5] = 'N'; sr[6] = 'X';
            send_cmd(kOpLeScanRsp, sr, 32u);
            break;
        }
        case InitState::enable_adv: {
            const uint8_t en = 1u;
            send_cmd(kOpLeAdvEnable, &en, 1u);
            break;
        }
        default:
            break;
    }
}

void BleStack::poll() {
    if (!tx_.read || state_ == InitState::idle || state_ == InitState::failed) return;
    for (unsigned iter = 0; iter < 4u; ++iter) {
        uint32_t got = 0u;
        if (tx_.read(tx_.context, hci_buf_, sizeof(hci_buf_), &got) != 0 || got < 5u) break;
        const uint8_t ptype = hci_buf_[3];
        if (ptype == 0x04u) handle_event(hci_buf_ + 4u, got - 4u);
        else if (ptype == 0x02u) handle_acl(hci_buf_ + 4u, got - 4u);
    }
}

void BleStack::handle_event(const uint8_t* ev, uint32_t len) {
    if (len < 2u) return;
    ++stats_.events_rx;
    const uint8_t code = ev[0];

    if (code == 0x0Eu && len >= 6u) { // Command Complete
        const uint16_t opcode = rd16le(ev + 3u);
        const uint8_t status  = ev[5];
        if (opcode == pending_opcode_) waiting_cmd_complete_ = false;
        if (status != 0u) {
            state_ = InitState::failed;
            return;
        }
        if (opcode == kOpReadBdAddr && len >= 12u) {
            for (size_t i = 0; i < 6u; ++i) bd_addr_[i] = ev[6u + i];
        }
        if (state_ == InitState::reset)                 { state_ = InitState::read_bd_addr; advance_init(); }
        else if (state_ == InitState::read_bd_addr)     { state_ = InitState::set_event_mask; advance_init(); }
        else if (state_ == InitState::set_event_mask)   { state_ = InitState::le_set_event_mask; advance_init(); }
        else if (state_ == InitState::le_set_event_mask){ state_ = InitState::set_adv_params; advance_init(); }
        else if (state_ == InitState::set_adv_params)   { state_ = InitState::set_adv_data; advance_init(); }
        else if (state_ == InitState::set_adv_data)     { state_ = InitState::set_scan_rsp; advance_init(); }
        else if (state_ == InitState::set_scan_rsp)     { state_ = InitState::enable_adv; advance_init(); }
        else if (state_ == InitState::enable_adv)       { state_ = InitState::ready; advertising_ = true; }
    } else if (code == 0x3Eu && len >= 6u && ev[2] == 0x01u) { // LE Connection Complete
        if (ev[3] == 0u) {
            conn_handle_ = rd16le(ev + 4u) & 0x0FFFu;
            advertising_ = false;
            ++stats_.connections;
        }
    } else if (code == 0x05u && len >= 5u) { // Disconnection Complete
        conn_handle_ = 0xFFFFu;
        if (state_ == InitState::ready) (void)set_advertising(true);
    }
}

void BleStack::handle_acl(const uint8_t* acl, uint32_t len) {
    if (len < 8u) return;
    const uint16_t handle = rd16le(acl + 0u) & 0x0FFFu;
    const uint16_t l2_len = rd16le(acl + 4u);
    const uint16_t cid    = rd16le(acl + 6u);
    if (cid == 0x0004u && uint32_t(8u + l2_len) <= len) {
        handle_att(handle, acl + 8u, l2_len);
    }
}

void BleStack::handle_att(uint16_t handle, const uint8_t* att, size_t len) {
    if (len == 0u) return;
    const uint8_t op = att[0];
    uint8_t rsp[80]{};

    if (op == 0x02u && len >= 3u) { // ATT_EXCHANGE_MTU_REQ
        rsp[0] = 0x03u;
        wr16le(rsp + 1u, 67u);
        (void)send_acl_att(handle, rsp, 3u);
    } else if (op == 0x10u && len >= 7u) { // ATT_READ_BY_GROUP_TYPE_REQ (Primary Services)
        const uint16_t start = rd16le(att + 1u);
        if (start <= 0x0011u) {
            rsp[0] = 0x11u;
            rsp[1] = 6u; // 2B start + 2B end + 2B UUID
            wr16le(rsp + 2u, 0x0011u);
            wr16le(rsp + 4u, 0x0015u);
            wr16le(rsp + 6u, 0xFFE0u);
            (void)send_acl_att(handle, rsp, 8u);
        } else {
            rsp[0] = 0x01u; rsp[1] = op; wr16le(rsp + 2u, start); rsp[4] = 0x0Au; // Attribute Not Found
            (void)send_acl_att(handle, rsp, 5u);
        }
    } else if (op == 0x08u && len >= 7u) { // ATT_READ_BY_TYPE_REQ (Characteristics)
        const uint16_t start = rd16le(att + 1u);
        if (start <= 0x0012u) {
            rsp[0] = 0x09u; rsp[1] = 7u;
            wr16le(rsp + 2u, 0x0012u); rsp[4] = 0x0Au; wr16le(rsp + 5u, 0x0013u); wr16le(rsp + 7u, 0xFFE1u);
            wr16le(rsp + 9u, 0x0014u); rsp[11] = 0x02u; wr16le(rsp + 12u, 0x0015u); wr16le(rsp + 14u, 0xFFE2u);
            (void)send_acl_att(handle, rsp, 16u);
        } else {
            rsp[0] = 0x01u; rsp[1] = op; wr16le(rsp + 2u, start); rsp[4] = 0x0Au;
            (void)send_acl_att(handle, rsp, 5u);
        }
    } else if (op == 0x0Au && len >= 3u) { // ATT_READ_REQ
        const uint16_t h = rd16le(att + 1u);
        if (h == 0x0015u && tel_cb_) {
            const size_t n = tel_cb_(cb_ctx_, rsp + 1u, 64u);
            rsp[0] = 0x0Bu;
            ++stats_.gatt_reads;
            (void)send_acl_att(handle, rsp, 1u + n);
        } else {
            rsp[0] = 0x01u; rsp[1] = op; wr16le(rsp + 2u, h); rsp[4] = 0x0Au;
            (void)send_acl_att(handle, rsp, 5u);
        }
    } else if ((op == 0x12u || op == 0x52u) && len >= 4u) { // ATT_WRITE_REQ / CMD
        const uint16_t h = rd16le(att + 1u);
        if (h == 0x0013u) {
            if (led_cb_) led_cb_(cb_ctx_, att[3] != 0u);
            ++stats_.gatt_writes;
            if (op == 0x12u) { rsp[0] = 0x13u; (void)send_acl_att(handle, rsp, 1u); }
        } else if (op == 0x12u) {
            rsp[0] = 0x01u; rsp[1] = op; wr16le(rsp + 2u, h); rsp[4] = 0x03u; // Write Not Permitted
            (void)send_acl_att(handle, rsp, 5u);
        }
    }
}

} // namespace pico2w
