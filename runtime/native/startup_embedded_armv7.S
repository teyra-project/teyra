/* KERNEL-01: armv7 embedded no-allocator reset path.
 *
 * The image loads at 0x00010000 through linker_embedded_armv7.ld. _reset
 * disables interrupts, installs the 8-byte-aligned static stack, clears .bss,
 * and enters the profile C startup. There is no multiboot header and no
 * hosted crt.
 */
.syntax unified
.arm
.section .text.entry, "ax", %progbits
.global _reset
.type _reset, %function
_reset:
    cpsid if
    ldr sp, =__stack_top
    mov fp, #0
    mov r0, #0
    ldr r1, =__bss_start
    ldr r2, =__bss_end
1:
    cmp r1, r2
    bhs 2f
    str r0, [r1], #4
    b 1b
2:
    bl veyra_embedded_start
3:
    wfi
    b 3b
.size _reset, . - _reset

.section .note.GNU-stack, "", %progbits
