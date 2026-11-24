/* KERNEL-02: 32-bit multiboot loader with an embedded ELF64 payload.
 *
 * The loader is the artifact QEMU loads. Its .kernel64 section is a
 * read-execute PT_LOAD whose file bytes are exactly kernel64.bin and whose
 * virtual/physical address is 0x00200000. There is no RWE segment.
 */
ENTRY(_reset)
PHDRS
{
  text PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
  payload PT_LOAD FLAGS(5);
}
SECTIONS
{
  . = 0x00100000;
  __loader_start = .;
  .multiboot : { KEEP(*(.multiboot)) } :text
  . = ALIGN(4096);
  .text : { *(.text.entry) *(.text*) } :text
  .rodata : { *(.rodata*) } :text
  .data : { *(.data*) } :data
  .bss : { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; } :data
  . = ALIGN(4096);
  .stack (NOLOAD) : { . += 16K; __loader_stack_top = .; } :data
  __loader_end = .;
  . = 0x00200000;
  .kernel64 : { __kernel64_start = .; KEEP(*(.kernel64)) __kernel64_end = .; } :payload
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.rel.*) *(.rela.*) }
}
ASSERT((ADDR(.multiboot) & 3) == 0, "multiboot header must be 4-byte aligned")
ASSERT(ADDR(.multiboot) < 0x00102000, "multiboot header must be in the first 8 KiB")
ASSERT(__kernel64_start == 0x00200000, "kernel payload must start at 2 MiB")
ASSERT(__kernel64_end > __kernel64_start, "kernel payload must be non-empty")
ASSERT(__kernel64_end <= 0x00800000, "kernel payload exceeds 6 MiB")
