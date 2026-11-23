/* KERNEL-01: i686 embedded no-allocator reset path.
 *
 * The image loads at 0x00010000 through linker_embedded_i686.ld. _reset
 * installs the static stack, clears .bss, and enters the profile C startup;
 * there is no multiboot header and no hosted crt.
 */
.section .text.entry, "ax", @progbits
.code32
.global _reset
.type _reset, @function
_reset:
    cli
    movl $__stack_top, %esp
    andl $-16, %esp
    xorl %ebp, %ebp
    cld
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    jbe 1f
    xorl %eax, %eax
    rep stosb
1:
    call veyra_embedded_start
2:
    cli
    hlt
    jmp 2b
.size _reset, . - _reset

.section .note.GNU-stack, "", @progbits
