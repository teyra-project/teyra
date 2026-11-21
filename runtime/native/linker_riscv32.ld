/* PLATFORM-03: riscv32 freestanding link profile. */
ENTRY(_start)
SECTIONS
{
  . = 0x00010000;
  .text : { *(.text.entry) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  .bss  : { *(COMMON) *(.bss*) }
  /DISCARD/ : { *(.comment) *(.note*) *(.riscv.attributes) *(.eh_frame*) }
}
