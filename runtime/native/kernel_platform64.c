/* KERNEL-02: x86_64 kernel platform core.
 *
 * Kernel.init calls vr_kernel_init before PageAllocator.init. This file owns
 * the final 4-level kernel page tables, the bootstrap static frame pool, the
 * frame ledger, the VMAP/MMIO cursors and the scalar primitives behind
 * @kernel:platform:
 *
 *   - Memory/AddressSpace (4 KiB VMAP mappings and translation queries)
 *   - Atomic<T> (actual-width LLVM/GCC atomic operations)
 *   - SpinLock (interrupt-saving test-and-set)
 *   - PerCpu slots (flat static storage, one block per CPU index)
 *   - Mmio<T>/Volatile<T> scalar volatile access
 *
 * It does not claim MEM-01 linearity. Every handle in the Teyra bundle carries
 * a runtime generation; copied handles are caught here. Interrupts, SMP, DMA
 * and the IOMMU are declared by the typed bundle but remain explicit cuts in
 * this implementation step.
 */
#if !defined(__x86_64__)
#error "kernel_platform64.c requires the x86_64-unknown-none target"
#endif

typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __INT32_TYPE__ i32;
typedef __UINT64_TYPE__ u64;
typedef __INT64_TYPE__ i64;
typedef __UINTPTR_TYPE__ uptr;
typedef __SIZE_TYPE__ usize;

#define TEYRA_TRAP_PLATFORM_INIT 30
#define TEYRA_TRAP_INTERRUPT 31
#define TEYRA_TRAP_PAGE_FAULT 32
#define TEYRA_TRAP_MMIO_INVALID 33
#define TEYRA_TRAP_DMA_INVALID 34
#define TEYRA_TRAP_SMP_INVALID 35
#define TEYRA_TRAP_ATOMIC_INVALID 36
#define TEYRA_TRAP_AP_FAULT 37
#define TEYRA_TRAP_CONTEXT 38
#define TEYRA_TRAP_WX 39
#define TEYRA_TRAP_IOMMU 40
#define TEYRA_TRAP_MAPPING 41
#define TEYRA_TRAP_PERCPU 42
#define TEYRA_TRAP_DEVICE 43
#define TEYRA_TRAP_TLB 44
#define TEYRA_TRAP_LOADER 45

#define TEYRA_BOOT_MAGIC 0x5645424Fu
#define TEYRA_BOOT_VERSION 2u
#define TEYRA_BOOT_CELLS 56u
#define TEYRA_BOOT_REGION_LIMIT 16u
#define TEYRA_REGION_USABLE 1
#define TEYRA_REGION_KERNEL 3
#define TEYRA_REGION_STACK 4
#define TEYRA_PAGE_BYTES 4096u
#define TEYRA_FRAME_SLOTS 128u
#define TEYRA_TABLE_FRAMES 64u
#define TEYRA_VMAP_BASE 0xFFFFA00000000000ull
#define TEYRA_MMIO_BASE 0xFFFFC00000000000ull
#define TEYRA_DIRECT_BASE 0xFFFF800000000000ull
#define TEYRA_MMIO_SLOT_BYTES 0x04000000ull
#define TEYRA_MMIO_SLOTS 32u
#define TEYRA_MMIO_MAX_PAGES 256u
#define TEYRA_NX (1ull << 63)
#define TEYRA_PRESENT 1ull
#define TEYRA_WRITABLE 2ull
#define TEYRA_PWT 8ull
#define TEYRA_PCD 16ull
#define TEYRA_PS 128ull

extern u8 __kernel_start[];
extern u8 __kernel_end[];
extern u8 __text_start[];
extern u8 __text_end[];
extern u8 __rodata_start[];
extern u8 __rodata_end[];
extern u8 __data_start[];
extern u8 __data_end[];
extern u8 __bss_start[];
extern u8 __bss_end[];
extern u8 __stack_bottom[];
extern u8 __stack_top[];
extern u8 teyra_kernel_pml4[];

extern void vr_fail(i32 code) __attribute__((noreturn));
extern void vr_kernel_frame_free(u64 physical);
/* Runtime page-frame allocator exported by runtime_freestanding64.c. */
extern i32 vr_kernel_frame_alloc(u64 *physical);
extern u64 vr_direct_map_base;

static _Alignas(4096) u8 table_pool[TEYRA_TABLE_FRAMES * TEYRA_PAGE_BYTES];
static u32 table_used;
static _Alignas(16) u8 percpu_pool[64u * 256u];
static u32 percpu_used;
static _Alignas(16) u64 boot_copy[TEYRA_BOOT_CELLS];
static u64 pml4_address;
static u64 vmap_cursor = TEYRA_VMAP_BASE;
static u32 mmio_next_slot;
static u32 mmio_generation[TEYRA_MMIO_SLOTS];
static u64 mmio_virtual[TEYRA_MMIO_SLOTS];
static u32 mmio_pages[TEYRA_MMIO_SLOTS];
static u8 mmio_live[TEYRA_MMIO_SLOTS];
static u32 platform_initialized;

typedef struct {
    u64 physical;
    u64 generation;
    u32 used;
    u32 mapped;
} KernelFrame;
static KernelFrame frame_ledger[TEYRA_FRAME_SLOTS];
static u64 frame_generation = 1;

static void *memory_set(void *destination, int value, usize count) {
    u8 *target = (u8 *)destination; usize index = 0;
    while (index < count) { target[index] = (u8)value; index += 1; }
    return destination;
}
static void *memory_copy(void *destination, const void *source, usize count) {
    u8 *target = (u8 *)destination; const u8 *input = (const u8 *)source; usize index = 0;
    while (index < count) { target[index] = input[index]; index += 1; }
    return destination;
}
static u64 align_down(u64 value, u64 alignment) { return value & ~(alignment - 1u); }
static u64 align_up(u64 value, u64 alignment) { return (value + alignment - 1u) & ~(alignment - 1u); }
static u64 *table_alloc(void) {
    if (table_used >= TEYRA_TABLE_FRAMES) { return (u64 *)0; }
    u64 *result = (u64 *)(table_pool + (usize)table_used * TEYRA_PAGE_BYTES);
    table_used += 1u;
    memory_set(result, 0, TEYRA_PAGE_BYTES);
    return result;
}
static u64 *entry_table(u64 *table, u64 index, u64 flags) {
    if ((table[index] & TEYRA_PRESENT) == 0u) {
        u64 *next = table_alloc();
        if (next == (u64 *)0) { return (u64 *)0; }
        table[index] = (u64)(uptr)next | flags | TEYRA_PRESENT | TEYRA_WRITABLE;
    }
    return (u64 *)(uptr)(table[index] & 0x000FFFFFFFFFF000ull);
}
static u64 *walk_create(u64 virtualAddress) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    u64 *pdpt = entry_table(pml4, (virtualAddress >> 39) & 511u, 0u);
    if (pdpt == (u64 *)0) { return (u64 *)0; }
    u64 *pd = entry_table(pdpt, (virtualAddress >> 30) & 511u, 0u);
    if (pd == (u64 *)0) { return (u64 *)0; }
    if ((pd[(virtualAddress >> 21) & 511u] & TEYRA_PS) != 0u) { return (u64 *)0; }
    u64 *pt = entry_table(pd, (virtualAddress >> 21) & 511u, 0u);
    return pt;
}
static u64 *walk(u64 virtualAddress) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    const u64 pml4e = pml4[(virtualAddress >> 39) & 511u];
    if ((pml4e & TEYRA_PRESENT) == 0u) { return (u64 *)0; }
    u64 *pdpt = (u64 *)(uptr)(pml4e & 0x000FFFFFFFFFF000ull);
    const u64 pdpte = pdpt[(virtualAddress >> 30) & 511u];
    if ((pdpte & TEYRA_PRESENT) == 0u) { return (u64 *)0; }
    if ((pdpte & TEYRA_PS) != 0u) { return (u64 *)0; }
    u64 *pd = (u64 *)(uptr)(pdpte & 0x000FFFFFFFFFF000ull);
    const u64 pde = pd[(virtualAddress >> 21) & 511u];
    if ((pde & TEYRA_PRESENT) == 0u) { return (u64 *)0; }
    if ((pde & TEYRA_PS) != 0u) { return (u64 *)0; }
    u64 *pt = (u64 *)(uptr)(pde & 0x000FFFFFFFFFF000ull);
    return pt;
}
static u64 mapping_flags(u64 access) {
    /* 0 = ReadOnly, 1 = ReadWrite, 2 = ReadExecute. */
    if (access == 2u) { return TEYRA_PRESENT; }
    if (access == 1u) { return TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX; }
    return TEYRA_PRESENT | TEYRA_NX;
}
static u64 decode_access(u64 entry) {
    if ((entry & TEYRA_PRESENT) == 0u) { return 0u; }
    if ((entry & TEYRA_NX) == 0u) { return (entry & TEYRA_WRITABLE) != 0u ? 4u : 3u; }
    return (entry & TEYRA_WRITABLE) != 0u ? 2u : 1u;
}
static i32 map_page(u64 virtualAddress, u64 physical, u64 flags) {
    u64 *pt = walk_create(virtualAddress);
    if (pt == (u64 *)0) { return 0; }
    pt[(virtualAddress >> 12) & 511u] = (physical & 0x000FFFFFFFFFF000ull) | flags;
    return 1;
}
static i32 unmap_page(u64 virtualAddress) {
    u64 *pt = walk(virtualAddress);
    if (pt == (u64 *)0) { return 0; }
    u64 *entry = &pt[(virtualAddress >> 12) & 511u];
    if ((*entry & TEYRA_PRESENT) == 0u) { return 0; }
    *entry = 0u;
    return 1;
}
static void flush_address(u64 virtualAddress) {
    __asm__ volatile ("invlpg (%0)" : : "r"(virtualAddress) : "memory");
}
static void load_cr3(u64 value) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(value) : "memory");
}
static void enable_write_protect(void) {
    u64 value;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(value));
    value |= 1ull << 16;
    __asm__ volatile ("mov %0, %%cr0" : : "r"(value) : "memory");
}
static i32 nx_supported(void) {
    u32 eax = 0x80000000u; u32 ebx = 0; u32 ecx = 0; u32 edx = 0;
    __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    if (eax < 0x80000001u) { return 0; }
    eax = 0x80000001u; ebx = 0; ecx = 0; edx = 0;
    __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (edx & (1u << 20)) != 0u;
}
static void map_range(u64 start, u64 end, u64 flags) {
    start = align_down(start, TEYRA_PAGE_BYTES);
    end = align_up(end, TEYRA_PAGE_BYTES);
    u64 address = start;
    while (address < end) {
        if (!map_page(address, address, flags)) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
        address += TEYRA_PAGE_BYTES;
    }
}
static void build_low_identity(void) {
    u64 address = 0u;
    while (address < 0x00800000ull) {
        if (!map_page(address, address, TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX)) {
            vr_fail(TEYRA_TRAP_PLATFORM_INIT);
        }
        address += TEYRA_PAGE_BYTES;
    }
    map_range(0x00008000ull, 0x00009000ull, TEYRA_PRESENT);
    map_range((u64)(uptr)__text_start, (u64)(uptr)__text_end, TEYRA_PRESENT);
    map_range((u64)(uptr)__rodata_start, (u64)(uptr)__rodata_end, TEYRA_PRESENT | TEYRA_NX);
    map_range((u64)(uptr)__data_start, (u64)(uptr)__data_end, TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX);
    map_range((u64)(uptr)__bss_start, (u64)(uptr)__bss_end, TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX);
    map_range((u64)(uptr)__stack_bottom, (u64)(uptr)__stack_top, TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX);
}
static void build_direct_map(void) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    u64 *pdpt = table_alloc();
    if (pdpt == (u64 *)0) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
    pml4[(TEYRA_DIRECT_BASE >> 39) & 511u] = (u64)(uptr)pdpt | TEYRA_PRESENT | TEYRA_WRITABLE;
    u32 gigabyte = 0;
    while (gigabyte < 4u) {
        u64 *pd = table_alloc();
        if (pd == (u64 *)0) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
        pdpt[gigabyte] = (u64)(uptr)pd | TEYRA_PRESENT | TEYRA_WRITABLE;
        u32 entry = 0;
        while (entry < 512u) {
            const u64 physical = ((u64)gigabyte << 30) | ((u64)entry << 21);
            if (gigabyte == 0u && entry == 0u) {
                /* The first two MiB contain the loader, low memory and the AP
                 * trampoline. Map them with 4 KiB pages so the direct map is
                 * NX even where the low kernel alias is executable. */
                u64 *pt = table_alloc();
                if (pt == (u64 *)0) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
                pd[entry] = (u64)(uptr)pt | TEYRA_PRESENT | TEYRA_WRITABLE;
                u32 page = 0u;
                while (page < 512u) {
                    pt[page] = (u64)page * TEYRA_PAGE_BYTES | TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_NX;
                    page += 1u;
                }
            } else if (physical >= 0x00800000ull) {
                pd[entry] = physical | TEYRA_PRESENT | TEYRA_WRITABLE | TEYRA_PS | TEYRA_NX;
            }
            entry += 1u;
        }
        gigabyte += 1u;
    }
}
static void build_empty_window(u64 base) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    u64 *pdpt = table_alloc();
    if (pdpt == (u64 *)0) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
    pml4[(base >> 39) & 511u] = (u64)(uptr)pdpt | TEYRA_PRESENT | TEYRA_WRITABLE;
}

i32 vr_kernel_init(const u64 *boot, i64 maxCpus, i64 dmaBytes) {
    if (platform_initialized != 0u) { return 1; }
    if (boot == (const u64 *)0 || boot[0] != (u64)TEYRA_BOOT_MAGIC || boot[1] != (u64)TEYRA_BOOT_VERSION ||
        boot[2] > (u64)TEYRA_BOOT_REGION_LIMIT) { return 3; }
    if (maxCpus < 1 || maxCpus > 64) { return 2; }
    if (dmaBytes != 0 && (dmaBytes < 1048576 || dmaBytes > 16777216 || (dmaBytes & (TEYRA_PAGE_BYTES - 1)) != 0)) { return 2; }
    if (!nx_supported()) { return 4; }
    u32 index = 0;
    while (index < TEYRA_BOOT_CELLS) { boot_copy[index] = boot[index]; index += 1u; }
    table_used = 0u; frame_generation += 1u; vmap_cursor = TEYRA_VMAP_BASE; mmio_next_slot = 0u;
    index = 0;
    while (index < TEYRA_MMIO_SLOTS) { mmio_live[index] = 0u; mmio_generation[index] += 1u; mmio_virtual[index] = 0u; mmio_pages[index] = 0u; index += 1u; }
    u64 *pml4 = table_alloc();
    if (pml4 == (u64 *)0) { return 6; }
    pml4_address = (u64)(uptr)pml4;
    build_low_identity();
    build_direct_map();
    build_empty_window(TEYRA_VMAP_BASE);
    build_empty_window(TEYRA_MMIO_BASE);
    enable_write_protect();
    load_cr3(pml4_address);
    /* PageAllocator.init reads this through the runtime's exported cell. */
    vr_direct_map_base = TEYRA_DIRECT_BASE;
    platform_initialized = 1u;
    return 0;
}
u64 vr_kernel_pml4_address(void) { return pml4_address; }
u64 vr_kernel_direct_base(void) { return TEYRA_DIRECT_BASE; }
i32 vr_kernel_ready(void) { return (i32)platform_initialized; }

/* Translation and permission queries used by paging/wx fixtures. */
u64 vr_kernel_translate(u64 virtualAddress, i64 *status) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    if (status) { *status = 0; }
    if ((pml4[(virtualAddress >> 39) & 511u] & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    u64 *pdpt = (u64 *)(uptr)(pml4[(virtualAddress >> 39) & 511u] & 0x000FFFFFFFFFF000ull);
    u64 entry = pdpt[(virtualAddress >> 30) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if ((entry & TEYRA_PS) != 0u) { return (entry & 0x000FFFFFC0000000ull) | (virtualAddress & 0x3FFFFFFFull); }
    u64 *pd = (u64 *)(uptr)(entry & 0x000FFFFFFFFFF000ull);
    entry = pd[(virtualAddress >> 21) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if ((entry & TEYRA_PS) != 0u) { return (entry & 0x000FFFFFFFE00000ull) | (virtualAddress & 0x1FFFFFull); }
    u64 *pt = (u64 *)(uptr)(entry & 0x000FFFFFFFFFF000ull);
    entry = pt[(virtualAddress >> 12) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if (status) { *status = 1; }
    return (entry & 0x000FFFFFFFFFF000ull) | (virtualAddress & 0xFFFull);
}
u64 vr_kernel_access(u64 virtualAddress, i64 *status) {
    u64 *pml4 = (u64 *)(uptr)pml4_address;
    if (status) { *status = 0; }
    if ((pml4[(virtualAddress >> 39) & 511u] & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    u64 *pdpt = (u64 *)(uptr)(pml4[(virtualAddress >> 39) & 511u] & 0x000FFFFFFFFFF000ull);
    u64 entry = pdpt[(virtualAddress >> 30) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if ((entry & TEYRA_PS) != 0u) { if (status) { *status = 1; } return decode_access(entry); }
    u64 *pd = (u64 *)(uptr)(entry & 0x000FFFFFFFFFF000ull);
    entry = pd[(virtualAddress >> 21) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if ((entry & TEYRA_PS) != 0u) { if (status) { *status = 1; } return decode_access(entry); }
    u64 *pt = (u64 *)(uptr)(entry & 0x000FFFFFFFFFF000ull);
    entry = pt[(virtualAddress >> 12) & 511u];
    if ((entry & TEYRA_PRESENT) == 0u) { if (status) { *status = 2; } return 0u; }
    if (status) { *status = 1; }
    return decode_access(entry);
}

/* VMAP reservations and 4 KiB mappings. */
u64 vr_kernel_reserve_vmap(u64 pages) {
    if (pages == 0u || pages > (1ull << 32)) { return 0u; }
    const u64 bytes = pages * TEYRA_PAGE_BYTES;
    if (vmap_cursor + bytes < vmap_cursor || vmap_cursor + bytes > TEYRA_MMIO_BASE) { return 0u; }
    const u64 result = vmap_cursor;
    vmap_cursor += bytes;
    return result;
}
i32 vr_kernel_space_map(u64 virtualAddress, u64 physical, u64 access) {
    if (virtualAddress < TEYRA_VMAP_BASE || virtualAddress >= TEYRA_MMIO_BASE) { return 6; }
    if ((virtualAddress & 0xFFFull) != 0u || (physical & 0xFFFull) != 0u) { return 1; }
    if (access == 2u) { return 8; }
    if (!map_page(virtualAddress, physical, mapping_flags(access))) { return 2; }
    flush_address(virtualAddress);
    return 0;
}
i32 vr_kernel_space_unmap(u64 virtualAddress) {
    if (!unmap_page(virtualAddress)) { return 3; }
    flush_address(virtualAddress);
    return 0;
}
i32 vr_kernel_space_protect(u64 virtualAddress, u64 access) {
    if (access == 2u) { return 8; }
    u64 *pt = walk(virtualAddress);
    if (pt == (u64 *)0) { return 3; }
    u64 *entry = &pt[(virtualAddress >> 12) & 511u];
    if ((*entry & TEYRA_PRESENT) == 0u) { return 3; }
    *entry = (*entry & 0x000FFFFFFFFFF000ull) | mapping_flags(access);
    flush_address(virtualAddress);
    return 0;
}

/* Frame ledger. AllocateFrame returns a direct-map address; release and map
 * checks use the physical address and a monotonic generation. */
i32 vr_kernel_frame_allocate(u64 *virtualAddress, u64 *physical, u64 *generation) {
    u32 index = 0u;
    while (index < TEYRA_FRAME_SLOTS) {
        if (frame_ledger[index].used == 0u) {
            u64 address = 0u;
            if (!vr_kernel_frame_alloc(&address)) { return 0; }
            frame_ledger[index].physical = address;
            frame_ledger[index].generation = frame_generation;
            frame_ledger[index].used = 1u;
            frame_ledger[index].mapped = 0u;
            if (virtualAddress) { *virtualAddress = TEYRA_DIRECT_BASE + address; }
            if (physical) { *physical = address; }
            if (generation) { *generation = frame_generation; }
            return 1;
        }
        index += 1u;
    }
    return 0;
}
i32 vr_kernel_frame_release(u64 physical, u64 generation) {
    u32 index = 0u;
    while (index < TEYRA_FRAME_SLOTS) {
        if (frame_ledger[index].used != 0u && frame_ledger[index].physical == physical) {
            if (frame_ledger[index].generation != generation) { return 6; }
            if (frame_ledger[index].mapped != 0u) { return 7; }
            frame_ledger[index].used = 0u;
            vr_kernel_frame_free(physical);
            return 0;
        }
        index += 1u;
    }
    return 3;
}
i32 vr_kernel_frame_mark_mapped(u64 physical, u64 generation, u32 mapped) {
    u32 index = 0u;
    while (index < TEYRA_FRAME_SLOTS) {
        if (frame_ledger[index].used != 0u && frame_ledger[index].physical == physical) {
            if (frame_ledger[index].generation != generation) { return 6; }
            frame_ledger[index].mapped = mapped;
            return 0;
        }
        index += 1u;
    }
    return 3;
}
u64 vr_kernel_frame_used(void) {
    u64 count = 0u; u32 index = 0u;
    while (index < TEYRA_FRAME_SLOTS) { if (frame_ledger[index].used != 0u) { count += 1u; } index += 1u; }
    return count;
}

/* Scalar atomics. The bundle passes the actual width so Atomic<u32> emits a
 * 32-bit operation instead of a 64-bit read-modify-write over its padding. */
static u64 atomic_order(u64 order, int write) {
    if (order == 2u) { return 5u; } /* SEQ_CST */
    if (order == 1u) { return write ? 3u : 2u; } /* RELEASE/ACQUIRE */
    return 0u;
}
void vr_kernel_atomic_load(void *out, u64 *cell, u64 size, u64 order) {
    const int memory_order = (int)atomic_order(order, 0);
    switch (size) {
        case 1u: { u8 *pointer = (u8 *)cell; *(u8 *)out = __atomic_load_n(pointer, memory_order); return; }
        case 2u: { u16 *pointer = (u16 *)cell; *(u16 *)out = __atomic_load_n(pointer, memory_order); return; }
        case 4u: { u32 *pointer = (u32 *)cell; *(u32 *)out = __atomic_load_n(pointer, memory_order); return; }
        case 8u: { u64 *pointer = (u64 *)cell; *(u64 *)out = __atomic_load_n(pointer, memory_order); return; }
        default: vr_fail(TEYRA_TRAP_ATOMIC_INVALID);
    }
}
void vr_kernel_atomic_store(u64 *cell, const void *value, u64 size, u64 order) {
    const int memory_order = (int)atomic_order(order, 1);
    switch (size) {
        case 1u: { u8 *pointer = (u8 *)cell; __atomic_store_n(pointer, *(const u8 *)value, memory_order); return; }
        case 2u: { u16 *pointer = (u16 *)cell; __atomic_store_n(pointer, *(const u16 *)value, memory_order); return; }
        case 4u: { u32 *pointer = (u32 *)cell; __atomic_store_n(pointer, *(const u32 *)value, memory_order); return; }
        case 8u: { u64 *pointer = (u64 *)cell; __atomic_store_n(pointer, *(const u64 *)value, memory_order); return; }
        default: vr_fail(TEYRA_TRAP_ATOMIC_INVALID);
    }
}
void vr_kernel_atomic_swap(void *out, u64 *cell, const void *value, u64 size, u64 order) {
    const int memory_order = (int)atomic_order(order, 0);
    switch (size) {
        case 1u: { u8 *pointer = (u8 *)cell; *(u8 *)out = __atomic_exchange_n(pointer, *(const u8 *)value, memory_order); return; }
        case 2u: { u16 *pointer = (u16 *)cell; *(u16 *)out = __atomic_exchange_n(pointer, *(const u16 *)value, memory_order); return; }
        case 4u: { u32 *pointer = (u32 *)cell; *(u32 *)out = __atomic_exchange_n(pointer, *(const u32 *)value, memory_order); return; }
        case 8u: { u64 *pointer = (u64 *)cell; *(u64 *)out = __atomic_exchange_n(pointer, *(const u64 *)value, memory_order); return; }
        default: vr_fail(TEYRA_TRAP_ATOMIC_INVALID);
    }
}
void vr_kernel_atomic_rmw(void *out, u64 *cell, const void *value, u64 size, u64 order, u64 operation) {
    const int memory_order = (int)atomic_order(order, 0);
    switch (size) {
        case 1u: { u8 *pointer = (u8 *)cell; const u8 input = *(const u8 *)value;
            *(u8 *)out = operation == 0u ? __atomic_fetch_add(pointer, input, memory_order) :
                operation == 1u ? __atomic_fetch_sub(pointer, input, memory_order) :
                operation == 2u ? __atomic_fetch_and(pointer, input, memory_order) :
                operation == 3u ? __atomic_fetch_or(pointer, input, memory_order) : __atomic_fetch_xor(pointer, input, memory_order); return; }
        case 2u: { u16 *pointer = (u16 *)cell; const u16 input = *(const u16 *)value;
            *(u16 *)out = operation == 0u ? __atomic_fetch_add(pointer, input, memory_order) :
                operation == 1u ? __atomic_fetch_sub(pointer, input, memory_order) :
                operation == 2u ? __atomic_fetch_and(pointer, input, memory_order) :
                operation == 3u ? __atomic_fetch_or(pointer, input, memory_order) : __atomic_fetch_xor(pointer, input, memory_order); return; }
        case 4u: { u32 *pointer = (u32 *)cell; const u32 input = *(const u32 *)value;
            *(u32 *)out = operation == 0u ? __atomic_fetch_add(pointer, input, memory_order) :
                operation == 1u ? __atomic_fetch_sub(pointer, input, memory_order) :
                operation == 2u ? __atomic_fetch_and(pointer, input, memory_order) :
                operation == 3u ? __atomic_fetch_or(pointer, input, memory_order) : __atomic_fetch_xor(pointer, input, memory_order); return; }
        case 8u: { u64 *pointer = (u64 *)cell; const u64 input = *(const u64 *)value;
            *(u64 *)out = operation == 0u ? __atomic_fetch_add(pointer, input, memory_order) :
                operation == 1u ? __atomic_fetch_sub(pointer, input, memory_order) :
                operation == 2u ? __atomic_fetch_and(pointer, input, memory_order) :
                operation == 3u ? __atomic_fetch_or(pointer, input, memory_order) : __atomic_fetch_xor(pointer, input, memory_order); return; }
        default: vr_fail(TEYRA_TRAP_ATOMIC_INVALID);
    }
}
void vr_kernel_atomic_cas(void *out, u64 *cell, const void *expected, const void *value, u64 size, u64 success, u64 failure) {
    const int successOrder = (int)atomic_order(success, 1);
    const int failureOrder = (int)atomic_order(failure, 0);
    switch (size) {
        case 1u: { u8 current = *(const u8 *)expected; const int ok = __atomic_compare_exchange_n((u8 *)cell, &current, *(const u8 *)value, 0, successOrder, failureOrder); *(u64 *)out = ok ? 0u : 1u; *(u8 *)((u8 *)out + 8) = current; return; }
        case 2u: { u16 current = *(const u16 *)expected; const int ok = __atomic_compare_exchange_n((u16 *)cell, &current, *(const u16 *)value, 0, successOrder, failureOrder); *(u64 *)out = ok ? 0u : 1u; *(u16 *)((u8 *)out + 8) = current; return; }
        case 4u: { u32 current = *(const u32 *)expected; const int ok = __atomic_compare_exchange_n((u32 *)cell, &current, *(const u32 *)value, 0, successOrder, failureOrder); *(u64 *)out = ok ? 0u : 1u; *(u32 *)((u8 *)out + 8) = current; return; }
        case 8u: { u64 current = *(const u64 *)expected; const int ok = __atomic_compare_exchange_n((u64 *)cell, &current, *(const u64 *)value, 0, successOrder, failureOrder); *(u64 *)out = ok ? 0u : 1u; *(u64 *)((u8 *)out + 8) = current; return; }
        default: vr_fail(TEYRA_TRAP_ATOMIC_INVALID);
    }
}
void vr_kernel_fence(u64 order) {
    if (order == 0u) { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
    else if (order == 1u) { __atomic_thread_fence(__ATOMIC_RELEASE); }
    else if (order == 2u) { __atomic_thread_fence(__ATOMIC_ACQ_REL); }
    else { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
}
void vr_kernel_compiler_fence(void) { __atomic_signal_fence(__ATOMIC_SEQ_CST); }

/* Interrupt-saving spin lock. The guard's flags are the RFLAGS image; bit 9 is
 * IF. A failed try returns 0; a success returns (flags << 1) | 1. */
u64 vr_kernel_spin_acquire(u64 *lock) {
    u64 flags = 0u;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    while (__atomic_exchange_n(lock, 1ull, __ATOMIC_ACQUIRE) != 0ull) {
        while (__atomic_load_n(lock, __ATOMIC_RELAXED) != 0ull) { __asm__ volatile ("pause" ::: "memory"); }
    }
    return flags;
}
u64 vr_kernel_spin_try(u64 *lock) {
    u64 flags = 0u;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    if (__atomic_exchange_n(lock, 1ull, __ATOMIC_ACQUIRE) != 0ull) {
        if ((flags & 0x200ull) != 0ull) { __asm__ volatile ("sti" ::: "memory"); }
        return 0ull;
    }
    return (flags << 1) | 1ull;
}
void vr_kernel_spin_unlock(u64 *lock, u64 generation, u64 cpu, u64 flags) {
    (void)generation;
    if (cpu != 0ull) { vr_fail(TEYRA_TRAP_CONTEXT); }
    __atomic_store_n(lock, 0ull, __ATOMIC_RELEASE);
    if ((flags & 0x200ull) != 0ull) { __asm__ volatile ("sti" ::: "memory"); }
}
u64 vr_kernel_cpu_index(void) { return 0ull; }
u64 vr_kernel_cpu_count(void) { return 1ull; }

/* Flat PerCpu storage. The bundle copies values in and out through an
 * explicit slot; no reference to static storage escapes across CPUs. */
u64 vr_kernel_percpu_base(u64 size) {
    if (size == 0u || size > 256u || percpu_used >= 64u) { vr_fail(TEYRA_TRAP_PERCPU); }
    u64 result = (u64)(uptr)(percpu_pool + (usize)percpu_used * 256u);
    percpu_used += 1u;
    memory_set((void *)(uptr)result, 0, 64u * 256u);
    return result;
}
void vr_kernel_percpu_init(u64 base, const void *value, u64 size, u64 count) {
    if (base == 0u || value == (const void *)0 || size > 256u || count > 64u) { vr_fail(TEYRA_TRAP_PERCPU); }
    u64 index = 0u;
    while (index < count) { memory_copy((void *)(uptr)(base + index * 256u), value, (usize)size); index += 1u; }
}
void vr_kernel_percpu_load(void *out, u64 base, u64 index, u64 size) {
    if (base == 0u || out == (void *)0 || size > 256u || index >= 64u) { vr_fail(TEYRA_TRAP_PERCPU); }
    memory_copy(out, (const void *)(uptr)(base + index * 256u), (usize)size);
}
void vr_kernel_percpu_store(u64 base, u64 index, const void *value, u64 size) {
    if (base == 0u || value == (const void *)0 || size > 256u || index >= 64u) { vr_fail(TEYRA_TRAP_PERCPU); }
    memory_copy((void *)(uptr)(base + index * 256u), value, (usize)size);
}

/* Device windows and MMIO mappings. A window is a trusted physical range; the
 * mapper rejects RAM, the kernel image, the loader and the payload stack. */
static u8 window_live[32];
static u64 window_physical[32];
static u64 window_length[32];
static u32 window_next;
static i32 addition_overflows(u64 left, u64 right) { return right > ~0ull - left; }
i32 vr_kernel_window_declare(u64 physical, u64 length) {
    if (window_next >= 32u || length == 0u || (physical & 0xFFFull) != 0u) { return 0; }
    if (addition_overflows(physical, length)) { return 0; }
    window_live[window_next] = 1u; window_physical[window_next] = physical; window_length[window_next] = length;
    window_next += 1u;
    return (i32)window_next;
}
static i32 range_overlaps(u64 start, u64 length, u64 otherStart, u64 otherLength) {
    if (addition_overflows(start, length) || addition_overflows(otherStart, otherLength)) { return 1; }
    return start < otherStart + otherLength && otherStart < start + length;
}
static i32 range_is_ram(u64 physical, u64 length) {
    if (range_overlaps(physical, length, (u64)(uptr)__kernel_start, (u64)(uptr)__kernel_end - (u64)(uptr)__kernel_start)) { return 1; }
    if (range_overlaps(physical, length, 0x00100000ull, 0x00100000ull)) { return 1; }
    u32 index = 0u;
    while (index < (u32)boot_copy[2] && index < TEYRA_BOOT_REGION_LIMIT) {
        const u64 cell = 4u + (u64)index * 3u;
        const i64 kind = (i64)boot_copy[cell + 2u];
        if (kind == TEYRA_REGION_USABLE && range_overlaps(physical, length, boot_copy[cell], boot_copy[cell + 1u])) { return 1; }
        index += 1u;
    }
    return 0;
}
/* Opens a window slot and maps [offset, offset+count*size) from its physical
 * base. Returns 0 and fills the five-cell handle on success, or an MmioError
 * number (1 invalid window, 2 invalid length, 3 alignment, 4 out of window,
 * 5 exhausted, 6 not device memory, 7 read-only). */
i32 vr_kernel_mmio_open(i32 window, u64 offset, u64 count, u64 writable, u64 elementSize, u64 *out) {
    if (window < 1 || window > (i32)window_next || out == (u64 *)0) { return 1; }
    const u32 slotIndex = (u32)window - 1u;
    if (window_live[slotIndex] == 0u) { return 1; }
    if (count == 0u || (elementSize != 1u && elementSize != 2u && elementSize != 4u && elementSize != 8u)) { return 2; }
    const u64 bytes = count * elementSize;
    if (bytes / elementSize != count || addition_overflows(bytes, TEYRA_PAGE_BYTES - 1u)) { return 2; }
    if (offset >= window_length[slotIndex] || bytes > window_length[slotIndex] - offset) { return 4; }
    if ((offset & (elementSize - 1u)) != 0u) { return 3; }
    if (addition_overflows(window_physical[slotIndex], offset)) { return 4; }
    const u64 physical = window_physical[slotIndex] + offset;
    if (range_is_ram(physical, bytes)) { return 6; }
    const u64 physicalPage = physical & ~(TEYRA_PAGE_BYTES - 1u);
    u32 slot = 0u;
    while (slot < TEYRA_MMIO_SLOTS) { if (mmio_live[slot] == 0u) { break; } slot += 1u; }
    if (slot >= TEYRA_MMIO_SLOTS) { return 5; }
    const u64 pages = (bytes + TEYRA_PAGE_BYTES - 1u) / TEYRA_PAGE_BYTES;
    if (pages == 0u || pages > TEYRA_MMIO_MAX_PAGES) { return 2; }
    const u64 virtualAddress = TEYRA_MMIO_BASE + (u64)slot * TEYRA_MMIO_SLOT_BYTES;
    u64 page = 0u;
    while (page < pages) {
        if (!map_page(virtualAddress + page * TEYRA_PAGE_BYTES, physicalPage + page * TEYRA_PAGE_BYTES,
            TEYRA_PRESENT | TEYRA_NX | TEYRA_PCD | TEYRA_PWT | (writable != 0u ? TEYRA_WRITABLE : 0ull))) {
            /* A failed map must not leave a partially visible window. */
            u64 rollback = 0u;
            while (rollback < page) {
                unmap_page(virtualAddress + rollback * TEYRA_PAGE_BYTES);
                flush_address(virtualAddress + rollback * TEYRA_PAGE_BYTES);
                rollback += 1u;
            }
            return 5;
        }
        flush_address(virtualAddress + page * TEYRA_PAGE_BYTES);
        page += 1u;
    }
    mmio_live[slot] = 1u;
    mmio_virtual[slot] = virtualAddress;
    mmio_pages[slot] = (u32)pages;
    mmio_generation[slot] += 1u;
    out[0] = virtualAddress + (physical & 0xFFFull);
    out[1] = bytes;
    out[2] = (u64)slot + 1u;
    out[3] = writable != 0u ? 1u : 0u;
    out[4] = (u64)mmio_generation[slot];
    return 0;
}
i32 vr_kernel_mmio_close(u64 mapping, u64 generation) {
    if (mapping == 0u || mapping > TEYRA_MMIO_SLOTS) { return 1; }
    const u32 slot = (u32)mapping - 1u;
    if (mmio_live[slot] == 0u || (u64)mmio_generation[slot] != generation) { return 1; }
    u32 page = 0u;
    while (page < mmio_pages[slot]) {
        unmap_page(mmio_virtual[slot] + (u64)page * TEYRA_PAGE_BYTES);
        flush_address(mmio_virtual[slot] + (u64)page * TEYRA_PAGE_BYTES);
        page += 1u;
    }
    mmio_live[slot] = 0u;
    mmio_pages[slot] = 0u;
    mmio_generation[slot] += 1u;
    return 0;
}
i32 vr_kernel_mmio_generation(u64 mapping) {
    if (mapping == 0u || mapping > TEYRA_MMIO_SLOTS) { return 0; }
    return (i32)mmio_generation[(u32)mapping - 1u];
}
static i32 mmio_width_valid(u64 size) {
    return size == 1u || size == 2u || size == 4u || size == 8u;
}
static void mmio_check_access(u64 address, u64 size) {
    if (!mmio_width_valid(size) || (address & (size - 1u)) != 0u) { vr_fail(TEYRA_TRAP_MMIO_INVALID); }
}
void vr_kernel_mmio_read(void *out, u64 address, u64 size, u64 order) {
    if (out == (void *)0) { vr_fail(TEYRA_TRAP_MMIO_INVALID); }
    mmio_check_access(address, size);
    if (order == 2u) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
    /* Teyra scalars live in eight-byte cells. Zero the cell before a narrow
     * read so the upper bytes are deterministic; the bundle restricts T to
     * unsigned scalars, so zero-extension is the defined value semantics. */
    *(u64 *)out = 0u;
    switch (size) {
        case 1u: *(u8 *)out = *(volatile u8 *)(uptr)address; break;
        case 2u: *(u16 *)out = *(volatile u16 *)(uptr)address; break;
        case 4u: *(u32 *)out = *(volatile u32 *)(uptr)address; break;
        case 8u: *(u64 *)out = *(volatile u64 *)(uptr)address; break;
        default: vr_fail(TEYRA_TRAP_MMIO_INVALID);
    }
    if (order == 1u || order == 2u) { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
}
void vr_kernel_mmio_write(u64 address, const void *value, u64 size, u64 order) {
    if (value == (const void *)0) { vr_fail(TEYRA_TRAP_MMIO_INVALID); }
    mmio_check_access(address, size);
    if (order == 1u || order == 2u) { __atomic_thread_fence(__ATOMIC_RELEASE); }
    switch (size) {
        case 1u: *(volatile u8 *)(uptr)address = *(const u8 *)value; break;
        case 2u: *(volatile u16 *)(uptr)address = *(const u16 *)value; break;
        case 4u: *(volatile u32 *)(uptr)address = *(const u32 *)value; break;
        case 8u: *(volatile u64 *)(uptr)address = *(const u64 *)value; break;
        default: vr_fail(TEYRA_TRAP_MMIO_INVALID);
    }
    if (order == 2u) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
}
void vr_kernel_mmio_modify(void *out, u64 address, const void *mask, const void *value, u64 size) {
    if (out == (void *)0 || mask == (const void *)0 || value == (const void *)0) { vr_fail(TEYRA_TRAP_MMIO_INVALID); }
    mmio_check_access(address, size);
    *(u64 *)out = 0u;
    switch (size) {
        case 1u: { volatile u8 *pointer = (volatile u8 *)(uptr)address; const u8 old = *pointer; const u8 result = (u8)((old & ~*(const u8 *)mask) | (*(const u8 *)value & *(const u8 *)mask)); *pointer = result; *(u8 *)out = old; return; }
        case 2u: { volatile u16 *pointer = (volatile u16 *)(uptr)address; const u16 old = *pointer; const u16 result = (u16)((old & ~*(const u16 *)mask) | (*(const u16 *)value & *(const u16 *)mask)); *pointer = result; *(u16 *)out = old; return; }
        case 4u: { volatile u32 *pointer = (volatile u32 *)(uptr)address; const u32 old = *pointer; const u32 result = (u32)((old & ~*(const u32 *)mask) | (*(const u32 *)value & *(const u32 *)mask)); *pointer = result; *(u32 *)out = old; return; }
        case 8u: { volatile u64 *pointer = (volatile u64 *)(uptr)address; const u64 old = *pointer; const u64 result = (old & ~*(const u64 *)mask) | (*(const u64 *)value & *(const u64 *)mask); *pointer = result; *(u64 *)out = old; return; }
        default: vr_fail(TEYRA_TRAP_MMIO_INVALID);
    }
}

/* Portable arch primitives used by @profile:arch. */
u64 vr_kernel_in8(u64 port) { u8 value; __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"((u16)port)); return (u64)value; }
u64 vr_kernel_in16(u64 port) { u16 value; __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"((u16)port)); return (u64)value; }
u64 vr_kernel_in32(u64 port) { u32 value; __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"((u16)port)); return (u64)value; }
void vr_kernel_out8(u64 port, u64 value) { __asm__ volatile ("outb %0, %1" : : "a"((u8)value), "Nd"((u16)port) : "memory"); }
void vr_kernel_out16(u64 port, u64 value) { __asm__ volatile ("outw %0, %1" : : "a"((u16)value), "Nd"((u16)port) : "memory"); }
void vr_kernel_out32(u64 port, u64 value) { __asm__ volatile ("outl %0, %1" : : "a"((u32)value), "Nd"((u16)port) : "memory"); }
u64 vr_kernel_read_cr2(void) { u64 value; __asm__ volatile ("mov %%cr2, %0" : "=r"(value)); return value; }
u64 vr_kernel_read_cr3(void) { u64 value; __asm__ volatile ("mov %%cr3, %0" : "=r"(value)); return value; }
void vr_kernel_write_cr3(u64 value) { load_cr3(value); }
void vr_kernel_invlpg(u64 value) { flush_address(value); }
void vr_kernel_cli(void) { __asm__ volatile ("cli" ::: "memory"); }
void vr_kernel_sti(void) { __asm__ volatile ("sti" ::: "memory"); }
void vr_kernel_hlt(void) { for (;;) { __asm__ volatile ("cli; hlt" ::: "memory"); } }
void vr_kernel_pause(void) { __asm__ volatile ("pause" ::: "memory"); }
u64 vr_kernel_rdtsc(void) { u32 low; u32 high; __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high)); return ((u64)high << 32) | (u64)low; }
void vr_kernel_platform_fail(void) { vr_fail(TEYRA_TRAP_PLATFORM_INIT); }
void vr_kernel_feature_fail(i64 code) { vr_fail(code < 0 || code > 126 ? TEYRA_TRAP_PLATFORM_INIT : (i32)code); }

/* Bundle-facing wrappers. The Teyra intrinsics use out-parameter records so
 * the C ABI never depends on Teyra aggregate layout. */
static u64 next_generation = 1;
u64 vr_kernel_next_generation(void) { const u64 value = next_generation; next_generation += 1u; return value; }
u64 vr_kernel_phys_to_virt(u64 physical) { return TEYRA_DIRECT_BASE + physical; }
void vr_kernel_frame_take_bundle(u64 *out) {
    u64 virtualAddress = 0u; u64 physical = 0u; u64 generation = 0u;
    const i32 ok = vr_kernel_frame_allocate(&virtualAddress, &physical, &generation);
    out[0] = ok ? 0u : 2u;
    out[1] = virtualAddress; out[2] = physical; out[3] = generation;
}
void vr_kernel_virt_to_phys_bundle(u64 *out, u64 virtualAddress) {
    i64 status = 0;
    const u64 physical = vr_kernel_translate(virtualAddress, &status);
    out[0] = status == 0 ? (physical == 0u ? 2u : 0u) : (u64)status;
    out[1] = physical;
}
void vr_kernel_space_translate_bundle(u64 *out, u64 virtualAddress) {
    i64 status = 0;
    const u64 physical = vr_kernel_translate(virtualAddress, &status);
    out[0] = status == 0 ? (physical == 0u ? 2u : 0u) : (u64)status;
    out[1] = physical;
}
void vr_kernel_space_access_bundle(u64 *out, u64 virtualAddress) {
    i64 status = 0;
    const u64 access = vr_kernel_access(virtualAddress, &status);
    out[0] = status == 0 ? (access == 0u ? 2u : 0u) : (u64)status;
    out[1] = access;
}
void vr_kernel_mmio_open_bundle(u64 *out, i32 window, u64 offset, u64 count, u64 writable, u64 elementSize) {
    u64 handle[5] = {0u, 0u, 0u, 0u, 0u};
    const i32 status = vr_kernel_mmio_open(window, offset, count, writable, elementSize, handle);
    out[0] = status == 0 ? 0u : (u64)status;
    out[1] = handle[0]; out[2] = handle[1]; out[3] = handle[2]; out[4] = handle[3]; out[5] = handle[4];
}
void vr_kernel_trap_value(void *out, i64 code) {
    (void)out;
    vr_kernel_feature_fail(code);
}
/* @profile:arch volatile primitives. */
u64 vr_kernel_volatile_load8(u64 address) { return (u64)*(volatile u8 *)(uptr)address; }
u64 vr_kernel_volatile_load16(u64 address) { return (u64)*(volatile u16 *)(uptr)address; }
u64 vr_kernel_volatile_load32(u64 address) { return (u64)*(volatile u32 *)(uptr)address; }
u64 vr_kernel_volatile_load64(u64 address) { return *(volatile u64 *)(uptr)address; }
void vr_kernel_volatile_store8(u64 address, u64 value) { *(volatile u8 *)(uptr)address = (u8)value; }
void vr_kernel_volatile_store16(u64 address, u64 value) { *(volatile u16 *)(uptr)address = (u16)value; }
void vr_kernel_volatile_store32(u64 address, u64 value) { *(volatile u32 *)(uptr)address = (u32)value; }
void vr_kernel_volatile_store64(u64 address, u64 value) { *(volatile u64 *)(uptr)address = value; }

/* Linker-layout queries used by paging fixtures and diagnostics. */
u64 vr_kernel_text_start(void) { return (u64)(uptr)__text_start; }
u64 vr_kernel_text_end(void) { return (u64)(uptr)__text_end; }
u64 vr_kernel_rodata_start(void) { return (u64)(uptr)__rodata_start; }
u64 vr_kernel_rodata_end(void) { return (u64)(uptr)__rodata_end; }
u64 vr_kernel_data_start(void) { return (u64)(uptr)__data_start; }
u64 vr_kernel_data_end(void) { return (u64)(uptr)__data_end; }
u64 vr_kernel_stack_bottom(void) { return (u64)(uptr)__stack_bottom; }
u64 vr_kernel_start_address(void) { return (u64)(uptr)__kernel_start; }
u64 vr_kernel_end_address(void) { return (u64)(uptr)__kernel_end; }

u64 vr_kernel_physical_address_of(const void *value) {
    const u64 address = (u64)(uptr)value;
    return address >= TEYRA_DIRECT_BASE ? address - TEYRA_DIRECT_BASE : address;
}
