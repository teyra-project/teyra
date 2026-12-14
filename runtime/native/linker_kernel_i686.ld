/* KERNEL-01: i686 multiboot 1 kernel image.
 *
 * .multiboot must remain the first output section and within the first 8 KiB
 * so QEMU's multiboot loader can find the header. .stack is NOBITS: it exists
 * in the address space but contributes no file bytes. The image cap keeps the
 * boot fixture well inside the 64 MiB QEMU machine.
 */
ENTRY(_reset)
SECTIONS
{
  . = 0x00100000;
  __kernel_start = .;
  .multiboot : { KEEP(*(.multiboot)) }
  .text : { *(.text.entry) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : {
    __bss_start = .;
    *(COMMON)
    *(.bss*)
    __bss_end = .;
  }
  . = ALIGN(16);
  .stack (NOLOAD) : { __stack_bottom = .; . += 64K; __stack_top = .; }
  __kernel_end = .;
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.rel.*) }
}
ASSERT((ADDR(.multiboot) & 3) == 0, "multiboot header must be 4-byte aligned")
ASSERT(ADDR(.multiboot) < 0x00102000, "multiboot header must be in the first 8 KiB")
ASSERT(__kernel_end <= 0x00400000, "kernel image exceeds 3 MiB")
