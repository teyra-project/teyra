/* KERNEL-01: i686 multiboot 1 boot information.
 *
 * veyra_boot_main receives the multiboot magic/info pair from _reset after
 * .bss has been cleared. It validates the boot protocol, turns the memory map
 * into the fixed 55-cell BootInfo contract, records the kernel and boot stack
 * ranges, writes the serial boot marker, and calls the compiler-emitted
 * kernel_start(ptr) wrapper. There is no libc, allocator or return path in
 * this file; the wrapper never returns.
 */
typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __INT32_TYPE__ i32;
typedef __UINT64_TYPE__ u64;
typedef __UINTPTR_TYPE__ uptr;
typedef __SIZE_TYPE__ usize;

#define VEYRA_MULTIBOOT_MAGIC 0x2BADB002u
#define VEYRA_BOOT_MAGIC 0x5645424Fu
#define VEYRA_BOOT_VERSION 1u
#define VEYRA_BOOT_CELLS 55u
#define VEYRA_BOOT_REGION_LIMIT 16u
#define VEYRA_REGION_USABLE 1u
#define VEYRA_REGION_RESERVED 2u
#define VEYRA_REGION_KERNEL 3u
#define VEYRA_REGION_STACK 4u
#define VEYRA_KERNEL_STACK_BYTES 65536u

#define MULTIBOOT_FLAG_MEMORY (1u << 0)
#define MULTIBOOT_FLAG_MMAP (1u << 6)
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

extern void vr_serial_init(void);
extern void vr_serial_write(const char *text);
extern void vr_kernel_returned(void) __attribute__((noreturn));
extern void vr_boot_invalid(void) __attribute__((noreturn));
extern void kernel_start(u64 *boot) __attribute__((noreturn));
extern u8 __kernel_start[];
extern u8 __kernel_end[];
extern u8 __stack_top[];

static _Alignas(8) u64 boot_cells[VEYRA_BOOT_CELLS];
static u32 boot_region_count;

static void add_region(u64 start, u64 length, u32 kind) {
    if (length == 0 || boot_region_count >= VEYRA_BOOT_REGION_LIMIT) { return; }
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
    if ((info->flags & MULTIBOOT_FLAG_MMAP) != 0 && info->mmap_length != 0) {
        u32 address = info->mmap_addr;
        const u32 end = address + info->mmap_length;
        u32 entries = 0;
        if (end < address) { vr_boot_invalid(); }
        while (address + 4u <= end && entries < MULTIBOOT_MMAP_MAX_ENTRIES) {
            const MultibootMmapEntry *entry = (const MultibootMmapEntry *)(uptr)address;
            const u32 step = entry->size + 4u;
            if (step < 8u || step > end - address) { break; }
            const u64 start = low_high(entry->base_low, entry->base_high);
            const u64 length = low_high(entry->length_low, entry->length_high);
            add_region(start, length, entry->type == MULTIBOOT_MEMORY_AVAILABLE ? VEYRA_REGION_USABLE : VEYRA_REGION_RESERVED);
            address += step;
            entries += 1u;
        }
    } else if ((info->flags & MULTIBOOT_FLAG_MEMORY) != 0) {
        add_region(0, (u64)info->mem_lower * 1024u, VEYRA_REGION_USABLE);
        add_region(0x00100000u, (u64)info->mem_upper * 1024u, VEYRA_REGION_USABLE);
    }
}

__attribute__((noreturn)) void veyra_boot_main(u32 magic, u32 info_address) {
    vr_serial_init();
    vr_serial_write("VEYRA-KERNEL-BOOT\n");
    if (magic != VEYRA_MULTIBOOT_MAGIC || info_address == 0) { vr_boot_invalid(); }
    const MultibootInfo *info = (const MultibootInfo *)(uptr)info_address;
    const u64 kernel_start_address = (u64)(uptr)__kernel_start;
    const u64 kernel_end_address = (u64)(uptr)__kernel_end;
    const u64 stack_top = (u64)(uptr)__stack_top;
    const u64 stack_bottom = stack_top >= VEYRA_KERNEL_STACK_BYTES ? stack_top - VEYRA_KERNEL_STACK_BYTES : 0;
    boot_cells[0] = (u64)VEYRA_BOOT_MAGIC;
    boot_cells[1] = (u64)VEYRA_BOOT_VERSION;
    boot_cells[2] = 0;
    boot_cells[3] = 0;
    add_region(kernel_start_address, kernel_end_address >= kernel_start_address ? kernel_end_address - kernel_start_address : 0, VEYRA_REGION_KERNEL);
    add_region(stack_bottom, stack_top >= stack_bottom ? stack_top - stack_bottom : 0, VEYRA_REGION_STACK);
    parse_memory_map(info);
    if (boot_region_count == 0) { vr_boot_invalid(); }
    boot_cells[2] = (u64)boot_region_count;
    boot_cells[52] = kernel_start_address;
    boot_cells[53] = kernel_end_address;
    boot_cells[54] = stack_top;
    kernel_start(boot_cells);
    vr_kernel_returned();
}
