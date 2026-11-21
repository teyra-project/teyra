/* PLATFORM-03: i686 freestanding link profile. Entry and load addresses are
 * intentionally explicit; a host runner may relocate the image. */
ENTRY(_start)
SECTIONS
{
  . = 0x00100000;
  .text : { *(.text.entry) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  .bss  : { *(COMMON) *(.bss*) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
