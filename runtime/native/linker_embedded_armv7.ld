/* KERNEL-01: armv7 embedded no-allocator image.
 *
 * .stack is a 16 KiB NOBITS reserve. A StaticArena profile adds the .arena
 * reserve in a later slice; the no-allocator variant deliberately omits it.
 */
ENTRY(_reset)
SECTIONS
{
  . = 0x00010000;
  .text : { *(.text.entry) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
  . = ALIGN(16);
  .stack (NOLOAD) : { . += 16K; __stack_top = .; }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.ARM.exidx*) *(.ARM.attributes) }
}
