/** @file
 * @brief Default simulation fault sink for the single-hart Z80 port.
 * Writes exit code 1 to virtual board port 0x01 and halts with interrupts masked.
 */
#include <stdint.h>

extern "C" [[noreturn]] __attribute__((weak)) void rtos_z80_fault() {
    asm volatile("di\nld a, 1\nout (0x01), a\nhalt" ::: "memory");
    for (;;) {
        asm volatile("halt" ::: "memory");
    }
}
