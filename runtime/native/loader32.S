/* KERNEL-02: i686 reset path, bootstrap page tables and the long-mode jump.
 *
 * The multiboot header must stay in the first 8 KiB. linker_loader32.ld places
 * .multiboot first at 0x00100000. The loader has no GDT/IDT before this code;
 * it installs a three-entry GDT and a PAE PML4 identity map for the first
 * 4 GiB with 1 GiB pages, then jumps to the 64-bit payload at 0x00200000.
 * This bootstrap map is RWX by construction; Kernel.init replaces it before
 * any other kernel subsystem runs (documented bootstrap W^X window).
 */
.set VEYRA_MULTIBOOT_HEADER_MAGIC, 0x1BADB002
.set VEYRA_MULTIBOOT_HEADER_FLAGS, 0x00000003
.set VEYRA_MULTIBOOT_HEADER_CHECKSUM, 0xE4524FFB

.section .multiboot, "a", @progbits
.align 4
.long VEYRA_MULTIBOOT_HEADER_MAGIC
.long VEYRA_MULTIBOOT_HEADER_FLAGS
.long VEYRA_MULTIBOOT_HEADER_CHECKSUM

.section .text.entry, "ax", @progbits
.code32
.global _reset
.type _reset, @function
_reset:
    cli
    movl $__loader_stack_top, %esp
    andl $-16, %esp
    xorl %ebp, %ebp
    movl %eax, %esi
    movl %ebx, %ebp
    cld
    movl $__bss_start, %ecx
    movl $__bss_end, %edx
    subl %ecx, %edx
    jbe 1f
    xorl %eax, %eax
    movl %ecx, %edi
    movl %edx, %ecx
    rep stosb
1:
    movl %esi, %eax
    movl %ebp, %ebx
    subl $8, %esp
    pushl %ebx
    pushl %eax
    call veyra_loader_main
2:
    cli
    hlt
    jmp 2b
.size _reset, . - _reset

/* void veyra_enter_long_mode(u64 *boot) */
.global veyra_enter_long_mode
.type veyra_enter_long_mode, @function
veyra_enter_long_mode:
    movl 4(%esp), %edi
    /* PML4[0] -> PDPT */
    movl $__loader_pml4, %eax
    movl $__loader_pdpt, %edx
    orl $0x003, %edx
    movl %edx, (%eax)
    movl $0, 4(%eax)
    /* PDPT[0..3] -> PD0..PD3 */
    movl $__loader_pdpt, %eax
    movl $__loader_pd0, %edx
    orl $0x003, %edx
    movl %edx, 0(%eax)
    movl $0, 4(%eax)
    movl $__loader_pd1, %edx
    orl $0x003, %edx
    movl %edx, 8(%eax)
    movl $0, 12(%eax)
    movl $__loader_pd2, %edx
    orl $0x003, %edx
    movl %edx, 16(%eax)
    movl $0, 20(%eax)
    movl $__loader_pd3, %edx
    orl $0x003, %edx
    movl %edx, 24(%eax)
    movl $0, 28(%eax)
    /* Four page directories, 512 two-MiB pages each. */
    movl $__loader_pd0, %ebx
    movl $0, %esi
    call veyra_fill_pd
    movl $__loader_pd1, %ebx
    movl $0x40000000, %esi
    call veyra_fill_pd
    movl $__loader_pd2, %ebx
    movl $0x80000000, %esi
    call veyra_fill_pd
    movl $__loader_pd3, %ebx
    movl $0xC0000000, %esi
    call veyra_fill_pd
    /* CR3 = PML4, CR4.PAE, EFER.LME|NXE, CR0.PG|WP. */
    movl $__loader_pml4, %eax
    movl %eax, %cr3
    movl %cr4, %eax
    orl $0x00000020, %eax
    movl %eax, %cr4
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x00000900, %eax
    wrmsr
    movl %cr0, %eax
    orl $0x80010000, %eax
    movl %eax, %cr0
    lgdt __loader_gdt_descriptor
    /* The boot pointer was left in EDI by the C call. */
    ljmp $0x08, $__loader_long_entry

/* Fill one PD with 512 two-MiB identity pages. EBX = PD, ESI = base. */
.type veyra_fill_pd, @function
veyra_fill_pd:
    xorl %ecx, %ecx
3:
    movl %esi, %eax
    orl $0x00000083, %eax
    movl %eax, (%ebx,%ecx,8)
    movl $0, 4(%ebx,%ecx,8)
    addl $0x00200000, %esi
    incl %ecx
    cmpl $512, %ecx
    jne 3b
    ret
.size veyra_fill_pd, . - veyra_fill_pd

.code64
.type __loader_long_entry, @function
__loader_long_entry:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movq %rdi, %rdi
    movabsq $0x00200000, %rax
    jmp *%rax
.size __loader_long_entry, . - __loader_long_entry

.section .rodata, "a", @progbits
.align 8
__loader_gdt:
    .quad 0x0000000000000000
    .quad 0x00AF9A000000FFFF
    .quad 0x00AF92000000FFFF
__loader_gdt_descriptor:
    .word 23
    .long __loader_gdt

.section .bss, "aw", @nobits
.align 4096
.global __loader_pml4
__loader_pml4:
    .zero 4096
.global __loader_pdpt
__loader_pdpt:
    .zero 4096
.global __loader_pd0
__loader_pd0:
    .zero 4096
.global __loader_pd1
__loader_pd1:
    .zero 4096
.global __loader_pd2
__loader_pd2:
    .zero 4096
.global __loader_pd3
__loader_pd3:
    .zero 4096

.section .note.GNU-stack, "", @progbits
