#ifndef NEXRT_CYW43_CONFIGPORT_H
#define NEXRT_CYW43_CONFIGPORT_H

/** @file
 * @brief Freestanding, zero-heap NexRT configuration port for cyw43-driver
 *        on Raspberry Pi Pico 2 W (RP2350 + CYW43439 Wi-Fi + Bluetooth).
 *
 * Uses PIO0 + DMA ch0/ch1 gSPI transport, keeps firmware/CLM/NVRAM/BT patches
 * strictly in XIP Flash (.rodata), disables lwIP and stdio printf, and maps
 * cyw43_malloc/free to disallowed traps because all buffers are boot-static.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pico 2 W CYW43439 pin assignments (from raspberrypi/pico-sdk boards/pico2_w.h). */
#define CYW43_PIN_WL_REG_ON    23u
#define CYW43_PIN_WL_DATA_OUT  24u
#define CYW43_PIN_WL_DATA_IN   24u
#define CYW43_PIN_WL_HOST_WAKE 24u
#define CYW43_PIN_WL_CS        25u
#define CYW43_PIN_WL_CLOCK     29u

#define CYW43_WL_GPIO_COUNT    3
#define CYW43_WL_GPIO_LED_PIN  0
#define CYW43_WL_GPIO_SMPS_PIN 1
#define CYW43_WL_GPIO_VBUS_PIN 2

/* Feature selection: gSPI + Wi-Fi + Bluetooth + WL_GPIO, zero lwIP / stdio. */
#define CYW43_USE_SPI                   1
#define CYW43_LWIP                      0
#define CYW43_ETH_SUPPORT_PBUF          0
#define CYW43_GPIO                      1
#define CYW43_ENABLE_BLUETOOTH          1
#define CYW43_ENABLE_BLUETOOTH_OVER_UART 0
#define CYW43_NETUTILS                  0
#define CYW43_NO_NETUTILS               1
#define CYW43_USE_STATS                 0
#define CYW43_USE_OTP_MAC               0
#define CYW43_RESOURCE_ATTRIBUTE        __attribute__((aligned(4)))
#define CYW43_CHIPSET_FIRMWARE_INCLUDE_FILE "firmware/wb43439A0_7_95_49_00_combined.h"
#define CYW43_WIFI_NVRAM_INCLUDE_FILE       "firmware/wifi_nvram_43439.h"

/* Suppress stdio printf and map assertions/panics to our bare-metal fault sink. */
#define CYW43_PRINTF(...) ((void)0)
#define CYW43_VDEBUG(...) ((void)0)
#define CYW43_DEBUG(...)  ((void)0)
#define CYW43_INFO(...)   ((void)0)
#define CYW43_WARN(...)   ((void)0)
#define CYW43_VERBOSE_DEBUG 0

#ifndef CYW43_FAIL_FAST_CHECK
#define CYW43_FAIL_FAST_CHECK(res) (res)
#endif

/* Single dedicated network/radio task owns the CYW43 instance. */
#define CYW43_THREAD_ENTER
#define CYW43_THREAD_EXIT
#define CYW43_THREAD_LOCK_CHECK

#define CYW43_NUM_GPIOS CYW43_WL_GPIO_COUNT
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#define CYW43_SDPCM_SEND_COMMON_WAIT cyw43_delay_us(100)
#define CYW43_DO_IOCTL_WAIT          cyw43_delay_us(100)

/* Zero-heap error codes matching cyw43-driver expectations (no <errno.h>). */
#define CYW43_EPERM       1
#define CYW43_EIO         5
#define CYW43_ENOMEM      12
#define CYW43_EINVAL      22
#define CYW43_ETIMEDOUT   110
#define CYW43_EOPNOTSUPP  95

/* Backplane and SPI timing defaults. */
#define CYW43_HOST_NAME "NexRT-Pico2W"
#define CYW43_BUS_MAX_BLOCK_SIZE 64
#define CYW43_BACKPLANE_READ_PAD_LEN_BYTES 16
#define CYW43_IOCTL_TIMEOUT_US 500000u
#define CYW43_SLEEP_MAX 50

#ifndef CYW43_EVENT_POLL_HOOK
#define CYW43_EVENT_POLL_HOOK do { } while (0)
#endif

/* Freestanding panic trap used by vendored cybt_shared_bus if corrupted. */
__attribute__((noreturn)) void cyw43_nexrt_panic(const char* msg);
#ifndef panic
#define panic(msg) cyw43_nexrt_panic(msg)
#endif

/* HAL timing & pin control implemented in drivers/pico2w/rp2350_hw.cpp and cyw43_pio_spi.cpp. */
uint32_t cyw43_hal_ticks_us(void);
uint32_t cyw43_hal_ticks_ms(void);
void cyw43_delay_us(uint32_t us);
void cyw43_delay_ms(uint32_t ms);

#define CYW43_HAL_PIN_MODE_INPUT     0
#define CYW43_HAL_PIN_MODE_OUTPUT    1
#define CYW43_HAL_PIN_PULL_NONE      0
#define CYW43_HAL_PIN_PULL_UP        1
#define CYW43_HAL_PIN_PULL_DOWN      2

#define cyw43_hal_pin_obj_t uint32_t
#define CYW43_PIN_WL_REG_ON_PIN cyw43_hal_pin_reg_on()

void cyw43_hal_pin_config(uint32_t pin, uint32_t mode, uint32_t pull, uint32_t alt);
void cyw43_hal_pin_low(uint32_t pin);
void cyw43_hal_pin_high(uint32_t pin);
int  cyw43_hal_pin_read(uint32_t pin);
void cyw43_hal_get_mac(int idx, uint8_t buf[6]);
void cyw43_hal_generate_laa_mac(int idx, uint8_t buf[6]);

/* Bluetooth shared-bus hooks used by cybt_shared_bus.c. */
#define CYW43_USE_HEX_BTFW 0
static inline int cyw43_hal_bus_bt_active(void) { return 1; }

/* cyw43_hal_ticks_ms helper expected by cyw43_ll.c. */
#define cyw43_hal_ticks_us cyw43_hal_ticks_us
#define cyw43_hal_ticks_ms cyw43_hal_ticks_ms

/* Memory routines from src/memory.cpp and rp2350_hw.cpp (no newlib heap). */
void* memset(void* dst, int value, size_t n);
void* memcpy(void* dst, const void* src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
int   memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
int   strncmp(const char* a, const char* b, size_t n);
char* strchr(const char* s, int c);

#ifdef __cplusplus
}
#endif

#endif /* NEXRT_CYW43_CONFIGPORT_H */
