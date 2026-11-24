/* KERNEL-02: x86_64 kernel payload with W^X program headers.
 *
 * The payload is linked at 0x00200000 and embedded as raw bytes in the loader.
 * .text is R E, .rodata is R and .data/.bss/.stack are RW. There is no RWE
 * PT_LOAD; __kernel_end stays below the 6 MiB payload window. Every boundary
 * Kernel.init maps is 4 KiB aligned.
 */
ENTRY(kernel64_entry)
PHDRS
{
  text PT_LOAD FLAGS(5);
  rodata PT_LOAD FLAGS(4);
  data PT_LOAD FLAGS(6);
}
SECTIONS
{
  . = 0x00200000;
  __kernel_start = .;
  __text_start = .;
  .text : { *(.text.entry) *(.text*) } :text
  . = ALIGN(4096);
  __text_end = .;
  __rodata_start = .;
  .rodata : { *(.rodata*) } :rodata
  . = ALIGN(4096);
  __rodata_end = .;
  __data_start = .;
  .data : { *(.data*) } :data
  . = ALIGN(4096);
  __data_end = .;
  .bss : { __bss_start = .; *(COMMON) *(.bss*) . = ALIGN(4096); __bss_end = .; } :data
  ASSERT(__bss_end <= 0x007F0000, "kernel data overlaps the reserved stack window")
  . = 0x007F0000;
  .stack (NOLOAD) : { __stack_bottom = .; . += 64K; __stack_top = .; } :data
  __kernel_end = .;
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.rel.*) *(.rela.*) }
}
ASSERT((__text_start & 4095) == 0, "text start must be page aligned")
ASSERT((__text_end & 4095) == 0, "text end must be page aligned")
ASSERT((__rodata_start & 4095) == 0, "rodata start must be page aligned")
ASSERT((__rodata_end & 4095) == 0, "rodata end must be page aligned")
ASSERT((__data_start & 4095) == 0, "data start must be page aligned")
ASSERT((__data_end & 4095) == 0, "data end must be page aligned")
ASSERT((__bss_start & 4095) == 0, "bss start must be page aligned")
ASSERT((__bss_end & 4095) == 0, "bss end must be page aligned")
ASSERT((__stack_bottom & 15) == 0, "stack must be 16-byte aligned")
ASSERT(__kernel_end <= 0x00800000, "kernel image exceeds the 6 MiB payload window")
