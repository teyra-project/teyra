/* KERNEL-02: 32-bit multiboot 1 loader for the x86_64 payload.
 *
 * QEMU loads only this ELF32 image. The 64-bit kernel is embedded as a raw
 * binary in the loader's .kernel64 section at 0x00200000; the loader parses the
 * multiboot memory map, builds the 56-cell BootInfo v2 in low .bss, writes the
 * loader marker to COM1, creates a PAE/PML4 bootstrap identity map and enters
 * long mode. The loader never returns: Kernel.init replaces CR3 with the final
 * W^X kernel page tables.
 *
 * This file is compiled for i686-unknown-none with no libc, no floating point
 * and no unwind tables. The only host interface is COM1 and the QEMU
 * isa-debug-exit port.
 */
#if !defined(__i386__)
#error "loader32.c requires the i686-unknown-none target"
#endif

typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __INT32_TYPE__ i32;
typedef __UINT64_TYPE__ u64;
typedef __UINTPTR_TYPE__ uptr;

#define TEYRA_MULTIBOOT_MAGIC 0x2BADB002u
#define TEYRA_BOOT_MAGIC 0x5645424Fu
#define TEYRA_BOOT_VERSION 2u
#define TEYRA_BOOT_CELLS 56u
#define TEYRA_BOOT_REGION_LIMIT 16u
#define TEYRA_REGION_USABLE 1u
#define TEYRA_REGION_RESERVED 2u
#define TEYRA_REGION_KERNEL 3u
#define TEYRA_REGION_STACK 4u
#define TEYRA_BOOT_FLAG_ACPI 1u
#define TEYRA_COM1 0x3F8u
#define TEYRA_LOADER_INVALID 45

#define MULTIBOOT_FLAG_MEMORY (1u << 0)
#define MULTIBOOT_FLAG_MMAP (1u << 6)
#define MULTIBOOT_FLAG_CONFIG (1u << 7)
#define MULTIBOOT_MEMORY_AVAILABLE 1u
#define MULTIBOOT_MMAP_MAX_ENTRIES 128u

typedef struct {
    u32 size;
    u32 base_low;
    u32 base_high;
    u32 length_low;
    u32 length_high;
    u32 type;
} MultibootMmapEntry;

typedef struct {
    u32 flags;
    u32 mem_lower;
    u32 mem_upper;
    u32 boot_device;
    u32 cmdline;
    u32 mods_count;
    u32 mods_addr;
    u32 syms[4];
    u32 mmap_length;
    u32 mmap_addr;
    u32 drives_length;
    u32 drives_addr;
    u32 config_table;
    u32 boot_loader_name;
    u32 apm_table;
    u32 vbe_control_info;
    u32 vbe_mode_info;
    u16 vbe_mode;
    u16 vbe_interface_seg;
    u16 vbe_interface_off;
    u16 vbe_interface_len;
} MultibootInfo;

extern u8 __loader_start[];
extern u8 __loader_end[];
extern u8 __kernel64_start[];
extern u8 __kernel64_end[];
extern u8 __bss_start[];
extern u8 __bss_end[];
extern void teyra_enter_long_mode(u64 *boot) __attribute__((noreturn));

static _Alignas(8) u64 boot_cells[TEYRA_BOOT_CELLS];
static u32 boot_region_count;

static void serial_putc(char value) {
    u8 status;
    do { __asm__ volatile ("inb %1, %0" : "=a"(status) : "Nd"((u16)(TEYRA_COM1 + 5u)) : "memory"); }
    while ((status & 0x20u) == 0);
    __asm__ volatile ("outb %0, %1" : : "a"((u8)value), "Nd"((u16)TEYRA_COM1) : "memory");
}
static void serial_write(const char *text) {
    while (*text) { serial_putc(*text); text += 1; }
}
static void serial_init(void) {
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x00), "Nd"((u16)(TEYRA_COM1 + 1u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x80), "Nd"((u16)(TEYRA_COM1 + 3u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x03), "Nd"((u16)(TEYRA_COM1 + 0u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x00), "Nd"((u16)(TEYRA_COM1 + 1u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x03), "Nd"((u16)(TEYRA_COM1 + 3u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0xC7), "Nd"((u16)(TEYRA_COM1 + 2u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x0B), "Nd"((u16)(TEYRA_COM1 + 4u)) : "memory");
}
static __attribute__((noreturn)) void loader_fail(void) {
    serial_write("TEYRA-LOADER-FAIL\n");
    __asm__ volatile ("outl %0, %1" : : "a"((u32)TEYRA_LOADER_INVALID), "Nd"((u16)0xF4u) : "memory");
    for (;;) { __asm__ volatile ("cli; hlt" ::: "memory"); }
}

static void add_region(u64 start, u64 length, u32 kind) {
    if (length == 0u || boot_region_count >= TEYRA_BOOT_REGION_LIMIT) { return; }
    const u32 at = 4u + boot_region_count * 3u;
    boot_cells[at] = start;
    boot_cells[at + 1u] = length;
    boot_cells[at + 2u] = (u64)kind;
    boot_region_count += 1u;
}
static u64 low_high(u32 low, u32 high) {
    return ((u64)high << 32) | (u64)low;
}
static void parse_memory_map(const MultibootInfo *info) {
    if ((info->flags & MULTIBOOT_FLAG_MMAP) != 0u && info->mmap_length != 0u) {
        u32 address = info->mmap_addr;
        const u32 end = address + info->mmap_length;
        u32 entries = 0;
        if (end < address) { loader_fail(); }
        while (address + 4u <= end && entries < MULTIBOOT_MMAP_MAX_ENTRIES) {
            const MultibootMmapEntry *entry = (const MultibootMmapEntry *)(uptr)address;
            const u32 step = entry->size + 4u;
            if (step < 8u || step > end - address) { break; }
            u64 start = low_high(entry->base_low, entry->base_high);
            u64 length = low_high(entry->length_low, entry->length_high);
            const u64 kind = entry->type == MULTIBOOT_MEMORY_AVAILABLE ? TEYRA_REGION_USABLE : TEYRA_REGION_RESERVED;
            /* The loader owns 1 MiB..2 MiB and the payload window is
             * 2 MiB..8 MiB. Usable low memory is clamped to 2 MiB so the page
             * allocator can never hand out loader bytes; Kernel's own region
             * subtraction removes the payload window. */
            if (kind == TEYRA_REGION_USABLE && start < 0x00200000u) {
                if (length <= 0x00200000u - start) { address += step; entries += 1u; continue; }
                length -= 0x00200000u - start;
                start = 0x00200000u;
            }
            add_region(start, length, kind);
            address += step;
            entries += 1u;
        }
    } else if ((info->flags & MULTIBOOT_FLAG_MEMORY) != 0u) {
        add_region(0u, (u64)info->mem_lower * 1024u, TEYRA_REGION_USABLE);
        add_region(0x00200000u, (u64)info->mem_upper * 1024u, TEYRA_REGION_USABLE);
    }
}
/* The multiboot config table is a bounded list of (flags, pointer) pairs.
 * Bit 0 marks the ACPI RSDP entry. A malformed or absent table leaves the
 * cell zero; ACPI is optional until a feature needs it. */
static u64 acpi_rsdp(const MultibootInfo *info) {
    if ((info->flags & MULTIBOOT_FLAG_CONFIG) == 0u || info->config_table == 0u) { return 0u; }
    const u32 *table = (const u32 *)(uptr)info->config_table;
    u32 index = 0;
    while (index < 64u) {
        const u32 flags = table[index * 2u];
        const u32 pointer = table[index * 2u + 1u];
        if (flags == 0u && pointer == 0u) { return 0u; }
        if ((flags & TEYRA_BOOT_FLAG_ACPI) != 0u) { return (u64)pointer; }
        index += 1u;
    }
    return 0u;
}

__attribute__((noreturn)) void teyra_loader_main(u32 magic, u32 info_address) {
    serial_init();
    serial_write("TEYRA-LOADER-BOOT\n");
    if (magic != TEYRA_MULTIBOOT_MAGIC || info_address == 0u) { loader_fail(); }
    const MultibootInfo *info = (const MultibootInfo *)(uptr)info_address;
    if ((info->flags & (MULTIBOOT_FLAG_MEMORY | MULTIBOOT_FLAG_MMAP)) == 0u) { loader_fail(); }

    u32 index = 0;
    while (index < TEYRA_BOOT_CELLS) { boot_cells[index] = 0u; index += 1u; }
    boot_cells[0] = (u64)TEYRA_BOOT_MAGIC;
    boot_cells[1] = (u64)TEYRA_BOOT_VERSION;
    boot_cells[2] = 0u;
    boot_cells[3] = 0u;

    add_region((u64)(uptr)__loader_start, (u64)(uptr)__loader_end - (u64)(uptr)__loader_start, TEYRA_REGION_RESERVED);
    add_region(0x00200000u, 0x00600000u, TEYRA_REGION_KERNEL);
    add_region(0x007F0000u, 0x00010000u, TEYRA_REGION_STACK);
    parse_memory_map(info);
    const u64 rsdp = acpi_rsdp(info);
    if (rsdp != 0u) { boot_cells[3] |= TEYRA_BOOT_FLAG_ACPI; }
    if (boot_region_count == 0u) { loader_fail(); }
    boot_cells[2] = (u64)boot_region_count;
    boot_cells[52] = 0x00200000u;
    boot_cells[53] = 0x00800000u;
    boot_cells[54] = 0x00800000u;
    boot_cells[55] = rsdp;
    const u64 payload_start = (u64)(uptr)__kernel64_start;
    const u64 payload_end = (u64)(uptr)__kernel64_end;
    if (payload_start != 0x00200000u || payload_end <= payload_start || payload_end > 0x00800000u) { loader_fail(); }
    teyra_enter_long_mode(boot_cells);
}
