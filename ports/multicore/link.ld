ENTRY(_start)
SECTIONS {
  . = image_base;
  .text : { KEEP(*(.text.boot)) *(.text .text.*) }
  .user_text : {
    _user_start = .;
    KEEP(*(.user_first))
    KEEP(*(.user_text .user_text.*))
    _user_end = .;
    . = _user_end == _user_start ? . : ALIGN(4096);
  }
  ASSERT(_user_end - _user_start <= 4096, "User text exceeds one page")
  PROVIDE(__global_pointer$ = . + 0x800);
  .rodata : { *(.rodata .rodata.*) }
  /* Preserve the RV32 cold-release flag across local software boots.
     Reinitialization currently covers zero-initialized private state only. */
  .boot_release : { *(.boot_release) }
  .data : { *(.data .data.* .sdata .sdata.*) }
  ASSERT(!DEFINED(amp_warm_restart) || SIZEOF(.data) == 0, "AMP restart requires zero-initialized mutable state")
  .preinit_array : { KEEP(*(.preinit_array*)) }
  ASSERT(SIZEOF(.preinit_array) == 0, "dynamic preinitialization")
  .init_array : { KEEP(*(.init_array* .ctors*)) }
  .fini_array : { KEEP(*(.fini_array* .dtors*)) }
  ASSERT(SIZEOF(.init_array) == 0 && SIZEOF(.fini_array) == 0, "dynamic lifetime")
  .bss (NOLOAD) : ALIGN(16) {
    _bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(16);
    _bss_end = .;
    /* Two 8 KiB trap stacks and two independent 8 KiB bootstrap stacks. */
    . += 16384;
    _stack_top = .;
    . += 16384;
    _boot_top = .;
  }
  ASSERT(_boot_top <= image_base + 0x800000, "partition overflow")
  .mailbox mail_base (NOLOAD) : {
    _mail_begin = .;
    KEEP(*(.mailbox))
    . = ALIGN(32);
    _mail_end = .;
  }
  ASSERT(SIZEOF(.mailbox) <= 4096, "mailbox overflow")
}
