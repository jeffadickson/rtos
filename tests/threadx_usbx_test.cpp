/** @file
 * @brief Host verification of vendored Eclipse ThreadX USBX (standalone device stack + CDC-ACM).
 */
#include "rtos_usbx.hpp"
#include <cassert>

namespace {

static uint8_t g_ux_pool[32768]{};

static uint8_t g_dev_framework[] = {
    // Device descriptor
    0x12, 0x01, 0x10, 0x01, 0xEF, 0x02, 0x01, 0x40,
    0x84, 0x84, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    // Config descriptor (total 67 bytes)
    0x09, 0x02, 0x43, 0x00, 0x02, 0x01, 0x00, 0xC0, 0x32,
    // IAD
    0x08, 0x0B, 0x00, 0x02, 0x02, 0x02, 0x01, 0x00,
    // Comm Interface
    0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x01, 0x00,
    0x05, 0x24, 0x00, 0x10, 0x01,
    0x05, 0x24, 0x01, 0x00, 0x01,
    0x04, 0x24, 0x02, 0x02,
    0x05, 0x24, 0x06, 0x00, 0x01,
    0x07, 0x05, 0x83, 0x03, 0x08, 0x00, 0xFF,
    // Data Interface
    0x09, 0x04, 0x01, 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00,
    0x07, 0x05, 0x81, 0x02, 0x40, 0x00, 0x00,
};

static uint8_t g_str_framework[] = {
    0x09, 0x04, 0x01, 0x05, 'N', 'e', 'x', 'R', 'T'
};
static uint8_t g_lang_id[] = { 0x09, 0x04 };

static ULONG g_fake_ms = 0u;
ULONG fake_time() { return ++g_fake_ms; }

VOID cdc_activate(VOID*) {}
VOID cdc_deactivate(VOID*) {}

} // namespace

int main() {
    assert(rtos::usb::init_standalone(g_ux_pool, sizeof(g_ux_pool), &fake_time) == UX_SUCCESS);

    assert(ux_device_stack_initialize(nullptr, 0u,
                                      g_dev_framework, sizeof(g_dev_framework),
                                      g_str_framework, sizeof(g_str_framework),
                                      g_lang_id, sizeof(g_lang_id),
                                      nullptr) == UX_SUCCESS);

    UX_SLAVE_CLASS_CDC_ACM_PARAMETER cdc_param{};
    cdc_param.ux_slave_class_cdc_acm_instance_activate = &cdc_activate;
    cdc_param.ux_slave_class_cdc_acm_instance_deactivate = &cdc_deactivate;
    assert(ux_device_stack_class_register(const_cast<UCHAR*>(_ux_system_slave_class_cdc_acm_name),
                                          _ux_device_class_cdc_acm_entry,
                                          1u, 0u, &cdc_param) == UX_SUCCESS);

    rtos::usb::pump_device();
    assert(_ux_utility_time_get() >= 1u);
    assert(ux_device_stack_uninitialize() == UX_SUCCESS);
    return 0;
}
