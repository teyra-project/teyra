/* PLATFORM-03: armv7 freestanding link profile. */
ENTRY(_start)
SECTIONS
{
  . = 0x00010000;
  .text : { *(.text.entry) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  .bss  : { *(COMMON) *(.bss*) }
  /DISCARD/ : { *(.comment) *(.note*) *(.ARM.exidx*) *(.ARM.attributes) *(.eh_frame*) }
}
