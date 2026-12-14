/* KERNEL-01: armv7 embedded image.
 *
 * .stack is a 16 KiB NOBITS reserve. A StaticArena profile also includes the
 * 64 KiB .arena NOBITS reserve and passes __static_arena_start/end to the
 * startup; the compiler emits that section only for allocator = "StaticArena".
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
  .stack (NOLOAD) : { __stack_bottom = .; . += 16K; __stack_top = .; }
  .arena (NOLOAD) : { __static_arena_start = .; . += 64K; __static_arena_end = .; }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.ARM.exidx*) *(.ARM.attributes) }
}
