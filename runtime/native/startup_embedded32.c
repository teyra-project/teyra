/* KERNEL-01: embedded profile startup.
 *
 * The compiler emits the _start() wrapper for an embedded profile whose
 * allocator is absent. _reset installs the static stack and clears .bss before
 * this function runs; the wrapper never returns. A StaticArena profile links a
 * 64 KiB .arena NOBITS range and initializes that root before entering the
 * _start(i64) wrapper with the token.
 */
typedef __UINT64_TYPE__ u64;

extern void vr_serial_init(void);
extern void vr_serial_write(const char *text);
extern void vr_kernel_returned(void) __attribute__((noreturn));

#if defined(VEYRA_EMBEDDED_STATIC_ARENA)
extern void vr_static_arena_init(void *start, u64 length);
extern u64 vr_static_arena_token(void);
extern unsigned char __static_arena_start[];
extern unsigned char __static_arena_end[];
extern void _start(u64 heap) __attribute__((noreturn));
#else
extern void _start(void) __attribute__((noreturn));
#endif

__attribute__((noreturn)) void veyra_embedded_start(void) {
    vr_serial_init();
    vr_serial_write("VEYRA-EMBEDDED-BOOT\n");
#if defined(VEYRA_EMBEDDED_STATIC_ARENA)
    vr_static_arena_init(__static_arena_start, (u64)(__static_arena_end - __static_arena_start));
    _start(vr_static_arena_token());
#else
    _start();
#endif
    vr_kernel_returned();
}
