/* KERNEL-01: embedded no-allocator profile startup.
 *
 * The compiler emits the _start() wrapper for an embedded profile whose
 * allocator is absent. _reset installs the static stack and clears .bss before
 * this function runs; the wrapper never returns. A StaticArena startup is a
 * later slice because allocator state is not implemented yet.
 */
extern void vr_serial_init(void);
extern void vr_serial_write(const char *text);
extern void vr_kernel_returned(void) __attribute__((noreturn));
extern void _start(void) __attribute__((noreturn));

__attribute__((noreturn)) void veyra_embedded_start(void) {
    vr_serial_init();
    vr_serial_write("VEYRA-EMBEDDED-BOOT\n");
    _start();
    vr_kernel_returned();
}
