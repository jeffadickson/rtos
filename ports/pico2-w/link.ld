/* Raspberry Pi Pico 2 W (RP2350 Dual Cortex-M33) linker script.
 * 4 MiB QSPI Flash split: 3584 KiB firmware (0x10000000..0x10380000) +
 *                         512 KiB JournalFs (0x10380000..0x10400000).
 * 520 KiB SRAM (0x20000000..0x20082000).
 */
ENTRY(Reset_Handler)
PROVIDE(__boot_stack_bytes = 4096);
PROVIDE(__boot_stack_total = 2 * __boot_stack_bytes);
/* Under -ffreestanding GCC/Clang mangle int main() as _Z4mainv per [basic.start.main]. */
PROVIDE(main = _Z4mainv);

MEMORY {
  FLASH         (rx)  : ORIGIN = 0x10000000, LENGTH = 3584K
  JOURNAL_FLASH (r)   : ORIGIN = 0x10380000, LENGTH = 512K
  RAM           (rwx) : ORIGIN = 0x20000000, LENGTH = 520K
}

SECTIONS {
  .vectors : {
    . = ALIGN(256);
    KEEP(*(.vectors))
    KEEP(*(.embedded_block))
  } > FLASH

  .text : {
    *(.text.start)
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
  } > FLASH

  .user_text : {
    _user_start = .;
    KEEP(*(.user_first))
    KEEP(*(.user_text .user_text.*))
    _user_end = .;
    . = _user_end == _user_start ? . : ALIGN(4096);
  } > FLASH
  ASSERT(_user_end - _user_start <= 4096, "User text exceeds one 4 KiB page")

  .ARM.extab : { *(.ARM.extab*) } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) } > FLASH

  .time_critical : ALIGN(4) {
    _time_critical_start = .;
    KEEP(*(.time_critical .time_critical.*))
    . = ALIGN(4);
    _time_critical_end = .;
  } > RAM AT > FLASH
  _time_critical_load = LOADADDR(.time_critical);

  .data : ALIGN(4) {
    _data_start = .;
    *(.data*)
    . = ALIGN(4);
    _data_end = .;
  } > RAM AT > FLASH
  _data_load = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(16) {
    _bss_start = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(16);
    _bss_end = .;
  } > RAM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > FLASH
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > FLASH
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > FLASH
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _journal_flash_start = ORIGIN(JOURNAL_FLASH);
  _journal_flash_size  = LENGTH(JOURNAL_FLASH);

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);
  _stack1_top = _stack_top - __boot_stack_bytes;
  _boot_stack_bottom = _stack_top - __boot_stack_total;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_total <= LENGTH(RAM) && (__boot_stack_bytes % 16) == 0, "Invalid boot stack reserve")
  ASSERT(_bss_end <= _boot_stack_bottom, "Static RAM overlaps boot/exception stacks")
  ASSERT(LOADADDR(.data) + SIZEOF(.data) <= ORIGIN(FLASH) + LENGTH(FLASH), "Firmware overflows FLASH partition")
}
