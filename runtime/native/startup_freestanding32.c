/* PLATFORM-03: freestanding startup for the 32-bit native profiles.
 *
 * The linker script places .text at the profile entry address and uses
 * _start as the entry symbol. A freestanding -none target has no operating
 * system ABI; after main returns the startup traps with the exit code in the
 * first argument register so a host runner can observe it. A profile with a
 * runner/syscall contract must supply its own exit sequence.
 */
typedef int i32;

i32 main(i32 argc, void *argv);

#if defined(__i386__)
__attribute__((noreturn)) static void veyra_exit(i32 code) {
    __asm__ volatile ("int $0x80" : : "a"(1), "b"(code) : "memory");
    for (;;) { __asm__ volatile ("hlt"); }
}
#elif defined(__arm__)
__attribute__((noreturn)) static void veyra_exit(i32 code) {
    register i32 r7 __asm__("r7") = 1;
    register i32 r0 __asm__("r0") = code;
    __asm__ volatile ("svc #0" : : "r"(r7), "r"(r0) : "memory");
    for (;;) { __asm__ volatile ("wfi"); }
}
#elif defined(__riscv)
__attribute__((noreturn)) static void veyra_exit(i32 code) {
    register i32 a0 __asm__("a0") = code;
    register i32 a7 __asm__("a7") = 93;
    __asm__ volatile ("ecall" : : "r"(a0), "r"(a7) : "memory");
    for (;;) { __asm__ volatile ("wfi"); }
}
#else
__attribute__((noreturn)) static void veyra_exit(i32 code) { (void)code; __builtin_trap(); }
#endif

__attribute__((noreturn)) void _start(void) {
    const i32 code = main(0, (void *)0);
    veyra_exit(code);
}
