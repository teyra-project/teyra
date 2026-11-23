/* KERNEL-01: i686 multiboot 1 reset path.
 *
 * The multiboot header must be 4-byte aligned and in the first 8 KiB of the
 * image; linker_kernel_i686.ld places .multiboot first at 0x00100000. _reset
 * is the ELF entry: it disables interrupts, installs the static stack, clears
 * .bss, and calls the profile C startup with the multiboot magic/info pair.
 * No hosted crt or libc participates in this path.
 */
.set MULTIBOOT_HEADER_MAGIC, 0x1BADB002
.set MULTIBOOT_HEADER_FLAGS, 0x00000003
.set MULTIBOOT_HEADER_CHECKSUM, 0xE4524FFB

.section .multiboot, "a", @progbits
.align 4
.long MULTIBOOT_HEADER_MAGIC
.long MULTIBOOT_HEADER_FLAGS
.long MULTIBOOT_HEADER_CHECKSUM

.section .text.entry, "ax", @progbits
.code32
.global _reset
.type _reset, @function
_reset:
    cli
    movl $__stack_top, %esp
    andl $-16, %esp
    xorl %ebp, %ebp
    movl %eax, %esi
    movl %ebx, %edx
    cld
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    jbe 1f
    xorl %eax, %eax
    rep stosb
1:
    movl %esi, %eax
    movl %edx, %ebx
    subl $8, %esp
    pushl %ebx
    pushl %eax
    call veyra_boot_main
2:
    cli
    hlt
    jmp 2b
.size _reset, . - _reset

.section .note.GNU-stack, "", @progbits
