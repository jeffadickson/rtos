/* NXP i.MX RT1180 Cortex-M33 (300 MHz boot / NETC TSN / EtherCAT core). */
ENTRY(Reset_Handler)
PROVIDE(__boot_stack_bytes = 4096);

MEMORY {
  ITCM       (rx)  : ORIGIN = 0x1FFE0000, LENGTH = 128K
  DTCM       (rwx) : ORIGIN = 0x30000000, LENGTH = 128K
  OCRAM2_AMP (rw)  : ORIGIN = 0x30500000, LENGTH = 64K
}

SECTIONS {
  .vectors : ALIGN(1024) {
    _vectors_start = .;
    KEEP(*(.vectors))
    . = ALIGN(16);
  } > ITCM

  .text : ALIGN(4) {
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
  } > ITCM

  .ARM.extab : { *(.ARM.extab*) } > ITCM
  .ARM.exidx : { *(.ARM.exidx*) } > ITCM

  .data : ALIGN(4) {
    _sdata = .;
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } > DTCM AT > ITCM
  _sidata = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(8) {
    _sbss = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(8);
    _ebss = .;
  } > DTCM

  .amp_shared (NOLOAD) : ALIGN(32) {
    _amp_shared_start = .;
    KEEP(*(.amp_shared .amp_shared.*))
    _amp_shared_end = .;
  } > OCRAM2_AMP

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > ITCM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > ITCM
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > ITCM
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(DTCM) + LENGTH(DTCM);
  _boot_stack_bottom = _stack_top - __boot_stack_bytes;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_bytes <= LENGTH(DTCM) && (__boot_stack_bytes % 8) == 0, "Invalid boot stack reserve")
  ASSERT(_ebss <= _boot_stack_bottom, "Static DTCM overlaps boot/exception stack")
}
