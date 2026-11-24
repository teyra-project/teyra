/* KERNEL-02: x86_64 profile startup.
 *
 * kernel64_entry has cleared .bss and installed the payload stack. This file
 * copies the loader's 56 BootInfo cells into a kernel .bss copy, validates the
 * v2 header, writes the kernel serial marker and calls the compiler-emitted
 * kernel_start(ptr) wrapper. A return is a runtime trap; there is no libc.
 */
typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __INT32_TYPE__ i32;
typedef __UINT64_TYPE__ u64;
typedef __UINTPTR_TYPE__ uptr;
typedef __SIZE_TYPE__ usize;

#define VEYRA_BOOT_MAGIC 0x5645424Fu
#define VEYRA_BOOT_VERSION 2u
#define VEYRA_BOOT_CELLS 56u
#define VEYRA_BOOT_REGION_LIMIT 16u

extern void vr_serial_init(void);
extern void vr_serial_write(const char *text);
extern void vr_kernel_returned(void) __attribute__((noreturn));
extern void vr_boot_invalid(void) __attribute__((noreturn));
extern void kernel_start(u64 *boot) __attribute__((noreturn));

static _Alignas(8) u64 boot_copy[VEYRA_BOOT_CELLS];

__attribute__((noreturn)) void veyra_kernel64_main(u64 *boot) {
    vr_serial_init();
    if (boot == (u64 *)0) { vr_boot_invalid(); }
    u32 index = 0;
    while (index < VEYRA_BOOT_CELLS) { boot_copy[index] = boot[index]; index += 1u; }
    if (boot_copy[0] != (u64)VEYRA_BOOT_MAGIC || boot_copy[1] != (u64)VEYRA_BOOT_VERSION ||
        boot_copy[2] > (u64)VEYRA_BOOT_REGION_LIMIT) {
        vr_boot_invalid();
    }
    vr_serial_write("VEYRA-KERNEL64-BOOT\n");
    kernel_start(boot_copy);
    vr_kernel_returned();
}
