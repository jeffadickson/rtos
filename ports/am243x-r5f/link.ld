/* TI Sitara LP-AM243 (dual Cortex-R5F R5FSS0 @ 800 MHz) linker script.
 * Exception vectors live in ATCM (0x00000000); code/data in MSRAM (0x70000000);
 * deterministic dual boot/trap stacks in BTCM (0x41010000).
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 4096);
PROVIDE(__boot_stack_total = 2 * __boot_stack_bytes);

MEMORY {
  ATCM  (rx)  : ORIGIN = 0x00000000, LENGTH = 64K
  BTCM  (rw)  : ORIGIN = 0x41010000, LENGTH = 64K
  MSRAM (rwx) : ORIGIN = 0x70000000, LENGTH = 512K
}

SECTIONS {
  .vectors : ALIGN(64) {
    _vectors_start = .;
    KEEP(*(.vectors))
    . = ALIGN(16);
  } > ATCM

  .text : ALIGN(4) {
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
  } > MSRAM

  .ARM.extab : { *(.ARM.extab*) } > MSRAM
  .ARM.exidx : { *(.ARM.exidx*) } > MSRAM

  .data : ALIGN(4) {
    _sdata = .;
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } > MSRAM

  .bss (NOLOAD) : ALIGN(8) {
    _sbss = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(8);
    _ebss = .;
  } > MSRAM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > MSRAM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > MSRAM
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > MSRAM
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(BTCM) + LENGTH(BTCM);
  _stack1_top = _stack_top - __boot_stack_bytes;
  _boot_stack_bottom = _stack_top - __boot_stack_total;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_total <= LENGTH(BTCM) && (__boot_stack_bytes % 8) == 0, "Invalid boot stack reserve")
}
