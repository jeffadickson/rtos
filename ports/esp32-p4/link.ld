/* Espressif ESP32-P4 (dual 400 MHz RV32IMAC HP cores) flat HP_L2MEM linker script.
 * Links inside 0x4FF20000..0x4FFAC000 (560 KiB) leaving room for L2 cache / ROM loader.
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 4096);
PROVIDE(__boot_stack_total = 2 * __boot_stack_bytes);

MEMORY {
  HP_L2MEM (rwx) : ORIGIN = 0x4FF20000, LENGTH = 560K
}

SECTIONS {
  .text : ALIGN(16) {
    KEEP(*(.text.start))
    *(.text .text.*)
    *(.rodata .rodata.* .srodata .srodata.*)
    . = ALIGN(16);
  } > HP_L2MEM

  .data : ALIGN(16) {
    _sdata = .;
    *(.data .data.* .sdata .sdata.*)
    . = ALIGN(16);
    _edata = .;
  } > HP_L2MEM

  .bss (NOLOAD) : ALIGN(16) {
    _bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(16);
    _bss_end = .;
  } > HP_L2MEM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > HP_L2MEM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > HP_L2MEM
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > HP_L2MEM
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(HP_L2MEM) + LENGTH(HP_L2MEM);
  _stack1_top = _stack_top - __boot_stack_bytes;
  _boot_stack_bottom = _stack_top - __boot_stack_total;
  ASSERT(__boot_stack_bytes >= 1024 && __boot_stack_total <= LENGTH(HP_L2MEM) && (__boot_stack_bytes % 16) == 0,
         "Invalid ESP32-P4 boot stack reserve")
  ASSERT(_bss_end <= _boot_stack_bottom, "ESP32-P4 HP_L2MEM overflow into boot stacks")
}
