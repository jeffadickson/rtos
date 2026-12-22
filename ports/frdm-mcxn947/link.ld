/* NXP FRDM-MCXN947 (dual Cortex-M33 @ 150 MHz) linker script.
 * 2 MiB internal dual-bank flash, 416 KiB contiguous SRAM0 (0x20000000).
 */
ENTRY(Reset_Handler)
PROVIDE(__boot_stack_bytes = 4096);
PROVIDE(__boot_stack_total = 2 * __boot_stack_bytes);

MEMORY {
  FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 2048K
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 416K
}

SECTIONS {
  .vectors : ALIGN(1024) {
    _vectors_start = .;
    KEEP(*(.vectors))
    . = ALIGN(1024);
    KEEP(*(.vectors_core1))
    . = ALIGN(16);
  } > FLASH

  .text : ALIGN(4) {
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
  } > FLASH

  .ARM.extab : { *(.ARM.extab*) } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) } > FLASH

  .data : ALIGN(4) {
    _sdata = .;
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH
  _sidata = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(8) {
    _sbss = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(8);
    _ebss = .;
  } > RAM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > FLASH
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > FLASH
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > FLASH
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);
  _stack1_top = _stack_top - __boot_stack_bytes;
  _boot_stack_bottom = _stack_top - __boot_stack_total;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_total <= LENGTH(RAM) && (__boot_stack_bytes % 8) == 0, "Invalid boot stack reserve")
  ASSERT(_ebss <= _boot_stack_bottom, "Static RAM overlaps boot/exception stacks")
}
