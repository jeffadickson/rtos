/* TI Hercules LAUNCHXL2-RM57L (RM57L843 lockstep Cortex-R5F, little-endian) linker script.
 * 4 MiB ECC Flash (0x00000000), 508 KiB ECC SRAM (0x08000000), 4 KiB retained SRAM (0x0807F000).
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 4096);

MEMORY {
  FLASH        (rx)  : ORIGIN = 0x00000000, LENGTH = 4096K
  RAM          (rwx) : ORIGIN = 0x08000000, LENGTH = 508K
  RETAINED_RAM (rw)  : ORIGIN = 0x0807F000, LENGTH = 4K
}

SECTIONS {
  .vectors : ALIGN(64) {
    _vectors_start = .;
    KEEP(*(.vectors))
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

  .retained (NOLOAD) : ALIGN(16) {
    _retained_start = .;
    KEEP(*(.retained .retained.*))
    _retained_end = .;
  } > RETAINED_RAM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > FLASH
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > FLASH
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > FLASH
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);
  _boot_stack_bottom = _stack_top - __boot_stack_bytes;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_bytes <= LENGTH(RAM) && (__boot_stack_bytes % 8) == 0,
         "Invalid Hercules boot stack reserve")
  ASSERT(_ebss <= _boot_stack_bottom, "Static RAM overlaps Hercules boot/exception stack")
}
