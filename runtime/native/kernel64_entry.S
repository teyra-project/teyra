/* KERNEL-02: x86_64 kernel payload entry.
 *
 * RDI holds the low-memory BootInfo v2 pointer from the loader. The payload's
 * .bss and .stack are NOLOAD and are not part of kernel64.bin, so this entry
 * installs __stack_top, clears .bss, preserves the boot pointer and calls the
 * profile C startup. It never returns.
 */
.section .text.entry, "ax", @progbits
.code64
.global kernel64_entry
.type kernel64_entry, @function
kernel64_entry:
    cli
    cld
    movq %rdi, %rbx
    movabsq $__stack_top, %rsp
    andq $-16, %rsp
    xorq %rbp, %rbp
    movabsq $__bss_start, %rdi
    movabsq $__bss_end, %rcx
    subq %rdi, %rcx
    jbe 1f
    xorl %eax, %eax
    rep stosb
1:
    movq %rbx, %rdi
    call veyra_kernel64_main
2:
    cli
    hlt
    jmp 2b
.size kernel64_entry, . - kernel64_entry

.section .note.GNU-stack, "", @progbits
