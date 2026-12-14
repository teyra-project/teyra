/* KERNEL-02: freestanding 64-bit native runtime.
 *
 * This file is compiled with -ffreestanding for the x86_64-unknown-none
 * kernel profile. It implements the 64-bit VStr/VArr/VResult layout from
 * runtime_layout_abi.h, clone/drop work contexts, the page allocator,
 * Box/Arena, serial/debug-exit traps and fail-closed file/process entries
 * without libc. It is a separate source from the 32-bit freestanding
 * runtime: pointers and array lengths are eight bytes, VStr is 16 bytes and
 * VArr is 48 bytes. Value cells stay eight bytes and eight-byte aligned.
 */
#if !defined(TEYRA_RUNTIME_HOST_TEST)
#if !defined(__SIZEOF_POINTER__) || __SIZEOF_POINTER__ != 8
#error "runtime_freestanding64.c requires a 64-bit pointer target"
#endif
#endif

#if defined(TEYRA_RUNTIME_HOST_TEST)
#include <stdlib.h>
#endif

typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __INT32_TYPE__ i32;
typedef __UINT64_TYPE__ u64;
typedef __INT64_TYPE__ i64;
typedef __SIZE_TYPE__ usize;
typedef __UINTPTR_TYPE__ uptr;

typedef struct { u32 len; u32 pad; u16 *data; } VStr;
typedef struct {
    u64 len;
    union { u64 cap; uptr drop_next; };
    u64 width;
    u8 *data;
    void (*clone)(void *, const void *, void *);
    void (*drop)(void *, void *);
} VArr;
typedef struct {
    _Alignas(8) u64 tag;
    union {
        VStr *text;
        VArr *items;
        i32 integer;
        u8 boolean;
        double floating;
    } payload;
} VResult;
typedef void (*VClone)(void *, const void *, void *);
typedef void (*VDrop)(void *, void *);
typedef struct { u32 width; VClone clone; VDrop drop; } VType;

#if !defined(TEYRA_RUNTIME_HOST_TEST)
_Static_assert(sizeof(void *) == 8, "freestanding64 requires eight-byte pointers");
_Static_assert(sizeof(VStr) == 16, "freestanding64 VStr layout changed");
_Static_assert(__builtin_offsetof(VStr, data) == 8, "freestanding64 VStr data offset changed");
_Static_assert(sizeof(VArr) == 48, "freestanding64 VArr layout changed");
_Static_assert(__builtin_offsetof(VArr, data) == 24, "freestanding64 VArr data offset changed");
_Static_assert(__builtin_offsetof(VArr, clone) == 32 && __builtin_offsetof(VArr, drop) == 40, "freestanding64 VArr callback offsets changed");
_Static_assert(sizeof(VResult) == 16, "freestanding64 VResult layout changed");
_Static_assert(_Alignof(VResult) == 8, "freestanding64 VResult alignment changed");
_Static_assert(__builtin_offsetof(VResult, payload) == 8, "freestanding64 VResult payload offset changed");
#endif

/* A bounded static arena. Allocation is monotonic; free is a no-op, so this
 * runtime is suitable for bounded freestanding probes and startup tests, not
 * for a long-lived application. A heap-backed profile can supply the same
 * symbols without changing generated IR. */
#ifndef TEYRA_FREESTANDING64_ARENA_BYTES
#define TEYRA_FREESTANDING64_ARENA_BYTES (16u * 1024u * 1024u)
#endif
#if TEYRA_FREESTANDING64_ARENA_BYTES > 0
static u8 arena[TEYRA_FREESTANDING64_ARENA_BYTES];
#endif
static u64 arena_used;

void *memcpy(void *destination, const void *source, usize count) {
    u8 *target = (u8 *)destination; const u8 *input = (const u8 *)source;
    usize index = 0; while (index < count) { target[index] = input[index]; index += 1; }
    return destination;
}
void *memmove(void *destination, const void *source, usize count) {
    u8 *target = (u8 *)destination; const u8 *input = (const u8 *)source;
    if (target < input) { usize index = 0; while (index < count) { target[index] = input[index]; index += 1; } }
    else { usize index = count; while (index > 0) { index -= 1; target[index] = input[index]; } }
    return destination;
}
void *memset(void *destination, int value, usize count) {
    u8 *target = (u8 *)destination; usize index = 0;
    while (index < count) { target[index] = (u8)value; index += 1; } return destination;
}
int memcmp(const void *left, const void *right, usize count) {
    const u8 *a = (const u8 *)left; const u8 *b = (const u8 *)right; usize index = 0;
    while (index < count) { if (a[index] != b[index]) { return a[index] < b[index] ? -1 : 1; } index += 1; }
    return 0;
}

/* Serial console, debug-exit and freestanding traps. The kernel/embedded
 * profile startup uses COM1 for the boot marker and panic report; QEMU's
 * isa-debug-exit device maps the byte written to 0xf4 into the host process
 * status as (code << 1) | 1. The guest therefore writes the raw code: the
 * device performs the shift. The hosted object/link probe still compiles
 * without a profile macro and keeps its original __builtin_trap failure
 * path. */
#define TEYRA_COM1 0x3F8u
#define TEYRA_EXIT_PANIC 70
/* Stable KERNEL-01 trap codes. Allocator/Box/Arena sites 20, 23 and 25 are
 * reserved here and start firing when the allocator slice lands. */
#define TEYRA_TRAP_ALLOC_STATE 20
#define TEYRA_TRAP_ALLOC_UNINITIALIZED 21
#define TEYRA_TRAP_KERNEL_RETURNED 22
#define TEYRA_TRAP_ARENA_CLOSED 23
#define TEYRA_TRAP_BOOT_INVALID 24
#define TEYRA_TRAP_BOX_INVALID 25
#define TEYRA_TRAP_INVALID_ARGUMENT 26

static void serial_putc(char value) {
#if defined(__i386__) || defined(__x86_64__)
    u8 status;
    do { __asm__ volatile ("inb %1, %0" : "=a"(status) : "Nd"((u16)(TEYRA_COM1 + 5u)) : "memory"); }
    while ((status & 0x20u) == 0);
    __asm__ volatile ("outb %0, %1" : : "a"((u8)value), "Nd"((u16)TEYRA_COM1) : "memory");
#else
    (void)value;
#endif
}
void vr_serial_init(void) {
#if defined(__i386__) || defined(__x86_64__)
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x00), "Nd"((u16)(TEYRA_COM1 + 1u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x80), "Nd"((u16)(TEYRA_COM1 + 3u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x03), "Nd"((u16)(TEYRA_COM1 + 0u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x00), "Nd"((u16)(TEYRA_COM1 + 1u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x03), "Nd"((u16)(TEYRA_COM1 + 3u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0xC7), "Nd"((u16)(TEYRA_COM1 + 2u)) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"((u8)0x0B), "Nd"((u16)(TEYRA_COM1 + 4u)) : "memory");
#endif
}
void vr_serial_write(const char *text) {
    if (!text) { return; }
    while (*text) { serial_putc(*text); text += 1; }
}
#if defined(TEYRA_FREESTANDING_PROFILE)
static void serial_write_decimal(i32 value) {
    char buffer[12];
    u32 at = 12u;
    u32 magnitude = value < 0 ? 0u - (u32)value : (u32)value;
    do { buffer[--at] = (char)('0' + (magnitude % 10u)); magnitude /= 10u; } while (magnitude != 0u);
    if (value < 0) { buffer[--at] = '-'; }
    while (at < 12u) { serial_putc(buffer[at]); at += 1u; }
}
static void serial_write_code_point(u32 code) {
    if (code < 0x80u) { serial_putc((char)code); }
    else if (code < 0x800u) { serial_putc((char)(0xC0u | (code >> 6))); serial_putc((char)(0x80u | (code & 63u))); }
    else if (code < 0x10000u) { serial_putc((char)(0xE0u | (code >> 12))); serial_putc((char)(0x80u | ((code >> 6) & 63u))); serial_putc((char)(0x80u | (code & 63u))); }
    else { serial_putc((char)(0xF0u | (code >> 18))); serial_putc((char)(0x80u | ((code >> 12) & 63u))); serial_putc((char)(0x80u | ((code >> 6) & 63u))); serial_putc((char)(0x80u | (code & 63u))); }
}
static void serial_write_utf16(const VStr *text) {
    if (!text) { return; }
    u32 index = 0;
    while (index < text->len) {
        u32 code = text->data[index];
        if (code >= 0xD800u && code <= 0xDBFFu && index + 1u < text->len && text->data[index + 1u] >= 0xDC00u && text->data[index + 1u] <= 0xDFFFu) {
            code = 0x10000u + ((code - 0xD800u) << 10) + (text->data[index + 1u] - 0xDC00u);
            index += 1u;
        } else if (code >= 0xD800u && code <= 0xDFFFu) { code = 0xFFFDu; }
        serial_write_code_point(code);
        index += 1u;
    }
}
static void vr_debug_exit(i32 code) {
#if defined(__i386__) || defined(__x86_64__)
    /* isa-debug-exit already shifts the written value; write the raw code. */
    __asm__ volatile ("outl %0, %1" : : "a"((u32)code), "Nd"((u16)0xF4u) : "memory");
#else
    (void)code;
#endif
}
static __attribute__((noreturn)) void vr_halt(void) {
#if defined(__i386__) || defined(__x86_64__)
    for (;;) { __asm__ volatile ("cli; hlt" ::: "memory"); }
#elif defined(__arm__)
    for (;;) { __asm__ volatile ("wfi"); }
#elif defined(__riscv)
    for (;;) { __asm__ volatile ("wfi"); }
#else
    for (;;) {}
#endif
}
_Noreturn void vr_fail(i32 code) {
#if defined(TEYRA_RUNTIME_HOST_TEST)
    exit((int)code);
#else
    vr_serial_write("TEYRA-FAIL ");
    serial_write_decimal(code);
    vr_serial_write("\n");
    vr_debug_exit(code);
    vr_halt();
#endif
}
_Noreturn void vr_panic(const VStr *message) {
    vr_serial_write("TEYRA-PANIC ");
    serial_write_utf16(message);
    vr_serial_write("\n");
    vr_debug_exit(TEYRA_EXIT_PANIC);
    vr_halt();
}
_Noreturn void vr_kernel_returned(void) {
    vr_serial_write("TEYRA-KERNEL-RETURNED\n");
    vr_debug_exit(TEYRA_TRAP_KERNEL_RETURNED);
    vr_halt();
}
_Noreturn void vr_boot_invalid(void) {
    vr_serial_write("TEYRA-BOOT-INVALID\n");
    vr_debug_exit(TEYRA_TRAP_BOOT_INVALID);
    vr_halt();
}
_Noreturn void vr_kernel_exit(i32 code) {
    if (code < 0 || code > 126) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    vr_debug_exit(code);
    vr_halt();
}
_Noreturn void vr_kernel_halt(void) { vr_halt(); }
/* Platform.write writes the exact UTF-16 string to COM1 without allocating.
 * A literal argument is a static VStr header, so this is also the only output
 * path available before the root allocator is initialized. */
void vr_platform_write(const VStr *text) { serial_write_utf16(text); }
#else
_Noreturn void vr_fail(i32 code) { (void)code; __builtin_trap(); }
_Noreturn void vr_panic(const VStr *message) { (void)message; __builtin_trap(); }
#endif

/* Profile startup installs the stack described by the linker script. */
void vr_stack_check(void) {
    unsigned char here;
#ifdef TEYRA_FREESTANDING_PROFILE
    extern unsigned char __stack_bottom[], __stack_top[];
    /* Leave room for one more maximum-sized frame plus the failure path.
       Embedded profiles provide a 16 KiB stack, kernels provide 64 KiB. */
    const usize low = (usize)__stack_bottom;
    const usize reserve = (usize)__stack_top - low <= 16384u ? 6144u : 18432u;
    if ((usize)&here < low + reserve) vr_fail(21);
#else
    static usize top;
    if (!top) top = (usize)&here;
    if ((usize)&here + 49152u < top) vr_fail(21);
#endif
}


/* Freestanding 64-bit division helpers. libgcc/compiler-rt are not linked;
 * these use only 32-bit-safe shifts and comparisons so they cannot recurse
 * through the very helpers they define. */
static u64 vr_udivmod64(u64 numerator, u64 denominator, u64 *remainder) {
    if (denominator == 0) { vr_fail(6); }
    u64 quotient = 0; u64 rest = 0; u32 index = 0;
    while (index < 64u) {
        quotient <<= 1;
        rest = (rest << 1) | (numerator >> 63);
        numerator <<= 1;
        if (rest >= denominator) { rest -= denominator; quotient |= 1; }
        index += 1u;
    }
    if (remainder) { *remainder = rest; }
    return quotient;
}
u64 __udivmoddi4(u64 numerator, u64 denominator, u64 *remainder) { return vr_udivmod64(numerator, denominator, remainder); }
u64 __udivdi3(u64 numerator, u64 denominator) { return vr_udivmod64(numerator, denominator, (u64 *)0); }
u64 __umoddi3(u64 numerator, u64 denominator) { u64 remainder = 0; vr_udivmod64(numerator, denominator, &remainder); return remainder; }
static u64 vr_magnitude64(i64 value) { return value < 0 ? (u64)0 - (u64)value : (u64)value; }
i64 __divdi3(i64 numerator, i64 denominator) {
    const u64 quotient = vr_udivmod64(vr_magnitude64(numerator), vr_magnitude64(denominator), (u64 *)0);
    return ((numerator < 0) != (denominator < 0)) ? (i64)((u64)0 - quotient) : (i64)quotient;
}
i64 __moddi3(i64 numerator, i64 denominator) {
    u64 remainder = 0;
    vr_udivmod64(vr_magnitude64(numerator), vr_magnitude64(denominator), &remainder);
    return numerator < 0 ? (i64)((u64)0 - remainder) : (i64)remainder;
}

/* 128-bit division helpers for compiler-emitted u128/i128 arithmetic. The
 * implementation uses only 128-bit shifts and comparisons, so it cannot
 * recurse through the helpers it defines. */
typedef unsigned __int128 u128;
typedef __int128 i128;
static u128 vr_udivmod128(u128 numerator, u128 denominator, u128 *remainder) {
    if (denominator == 0) { vr_fail(6); }
    u128 quotient = 0; u128 rest = 0; u32 index = 0;
    while (index < 128u) {
        quotient <<= 1;
        rest = (rest << 1) | (numerator >> 127);
        numerator <<= 1;
        if (rest >= denominator) { rest -= denominator; quotient |= 1; }
        index += 1u;
    }
    if (remainder) { *remainder = rest; }
    return quotient;
}
u128 __udivti3(u128 numerator, u128 denominator) { return vr_udivmod128(numerator, denominator, (u128 *)0); }
u128 __umodti3(u128 numerator, u128 denominator) { u128 rest = 0; vr_udivmod128(numerator, denominator, &rest); return rest; }
u128 __udivmodti4(u128 numerator, u128 denominator, u128 *remainder) { return vr_udivmod128(numerator, denominator, remainder); }
static u128 vr_magnitude128(i128 value) { return value < 0 ? (u128)0 - (u128)value : (u128)value; }
i128 __divti3(i128 numerator, i128 denominator) {
    const u128 quotient = vr_udivmod128(vr_magnitude128(numerator), vr_magnitude128(denominator), (u128 *)0);
    return ((numerator < 0) != (denominator < 0)) ? (i128)((u128)0 - quotient) : (i128)quotient;
}
i128 __modti3(i128 numerator, i128 denominator) {
    u128 rest = 0;
    vr_udivmod128(vr_magnitude128(numerator), vr_magnitude128(denominator), &rest);
    return numerator < 0 ? (i128)((u128)0 - rest) : (i128)rest;
}

#if defined(TEYRA_FREESTANDING_PROFILE)
/* KERNEL-01 allocator, Box and Arena runtime.
 *
 * The kernel root allocator is a bounded first-fit page free list built from
 * the BootInfo usable regions. It excludes the kernel image, the boot stack
 * and the stackTop window. Released page blocks return to the bounded list;
 * adjacent blocks are not coalesced in this slice. The embedded profile uses
 * the linker-provided .arena range instead of boot memory.
 *
 * Every managed allocation has a 32-byte header immediately before its
 * payload. The owner is 1 for the page allocator, 2 for the static arena and
 * an arena id (>= 16) for arena-owned allocations. Page allocations are also
 * tracked in a bounded ledger so release can validate the original block.
 */
#define TEYRA_ALLOC_PAGE_BYTES 4096u
#define TEYRA_ALLOC_HEADER_BYTES 32u
#define TEYRA_ALLOC_MAGIC 0x56414C4Cu /* "VALLOC" */
#define TEYRA_ALLOC_OWNER_NONE 0u
#define TEYRA_ALLOC_OWNER_PAGE 1u
#define TEYRA_ALLOC_OWNER_STATIC 2u
#define TEYRA_ALLOC_OWNER_ARENA 16u
#define TEYRA_ALLOC_MAX_BLOCKS 128u
#define TEYRA_ALLOC_MAX_RECORDS 128u
#define TEYRA_ALLOC_MAX_ARENAS 8u
#define TEYRA_ALLOC_BOOT_CELLS 56u
#define TEYRA_ALLOC_BOOT_MAGIC 0x5645424Fu
#define TEYRA_ALLOC_BOOT_VERSION 2u
#define TEYRA_ALLOC_REGION_LIMIT 16u
#define TEYRA_ALLOC_REGION_USABLE 1
#define TEYRA_ALLOC_REGION_STACK 4
#define TEYRA_ALLOC_STACK_BYTES 65536u

typedef struct {
    u64 magic;
    u64 owner;
    u64 size;
    u64 generation;
} VAllocHeader;
typedef struct {
    u64 address;
    u64 size;
    u64 owner;
} VAllocation;
typedef struct {
    u64 id;
    u64 cursor;
    u64 limit;
} VArena;
typedef struct {
    u64 start;
    u32 pages;
    u32 allocated;
} VPageBlock;
typedef struct {
    u64 header;
    u64 start;
    u32 pages;
    u32 allocated;
} VAllocRecord;
typedef struct {
    u32 open;
    u32 page_owned;
    u64 id;
    u64 base;
    u64 size;
    u64 cursor;
    u64 limit;
} VArenaState;

_Static_assert(sizeof(VAllocHeader) == TEYRA_ALLOC_HEADER_BYTES, "VAllocHeader must be 32 bytes");
_Static_assert(sizeof(VAllocation) == 24, "VAllocation must be three cells");
_Static_assert(sizeof(VArena) == 24, "VArena must be three cells");

static VPageBlock alloc_blocks[TEYRA_ALLOC_MAX_BLOCKS];
static u32 alloc_block_count;
static VAllocRecord alloc_records[TEYRA_ALLOC_MAX_RECORDS];
static u32 alloc_record_count;
static u32 page_allocator_initialized;
static u32 static_arena_initialized;
static u64 static_arena_base;
static u64 static_arena_cursor;
static u64 static_arena_limit;
static VAllocation alloc_last;
static VArenaState alloc_arenas[TEYRA_ALLOC_MAX_ARENAS];
/* Kernel.init sets the final direct-map base before PageAllocator.init. A
 * physical block is addressed as base + physical; page tables and DMA use the
 * physical address. The legacy i686 runtime keeps a zero base. */
u64 vr_direct_map_base;
static u64 alloc_used_pages;
static u64 alloc_next_arena_id = TEYRA_ALLOC_OWNER_ARENA;

static u64 align_up_u64(u64 value, u64 alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}
static void clear_allocation(VAllocation *value) {
    value->address = 0; value->size = 0; value->owner = 0;
}
static i32 valid_alignment(i64 alignment) {
    if (alignment < 8 || alignment > 4096) { return 0; }
    if (((u64)alignment & ((u64)alignment - 1u)) != 0u) { return 0; }
    return 1;
}
static i32 page_add_block(u64 start, u64 end) {
    start = align_up_u64(start, TEYRA_ALLOC_PAGE_BYTES);
    end = end & ~((u64)TEYRA_ALLOC_PAGE_BYTES - 1u);
    if (end <= start) { return 0; }
    const u64 bytes = end - start;
    if (bytes / TEYRA_ALLOC_PAGE_BYTES > 4294967295u) { return 0; }
    i32 slot = -1; u32 index = 0;
    while (index < alloc_block_count) {
        if (!alloc_blocks[index].allocated && alloc_blocks[index].pages == 0u) { slot = index; break; }
        index += 1;
    }
    if (slot < 0) {
        if (alloc_block_count >= TEYRA_ALLOC_MAX_BLOCKS) { return 0; }
        slot = (i32)alloc_block_count; alloc_block_count += 1u;
    }
    alloc_blocks[slot].start = start;
    alloc_blocks[slot].pages = (u32)(bytes / TEYRA_ALLOC_PAGE_BYTES);
    alloc_blocks[slot].allocated = 0;
    return 1;
}
/* Subtract one reserved range, keeping the pieces on either side. */
static void page_add_after_stack(u64 start, u64 end, u32 at, const u64 *cells) {
    const u64 count = cells[2];
    u32 index = at;
    while (index < count && index < TEYRA_ALLOC_REGION_LIMIT) {
        const u64 region = 4u + (u64)index * 3u;
        const i32 kind = (i32)cells[region + 2u];
        if (kind == TEYRA_ALLOC_REGION_STACK) {
            const u64 stack_start = cells[region];
            const u64 stack_length = cells[region + 1u];
            const u64 stack_end = stack_start + stack_length;
            if (stack_length != 0u && stack_start < end && stack_end > start) {
                if (start < stack_start) { page_add_after_stack(start, stack_start, index + 1u, cells); }
                if (stack_end >= end) { return; }
                start = stack_end;
            }
        }
        index += 1u;
    }
    const u64 stack_top = cells[54];
    const u64 stack_bottom = stack_top >= TEYRA_ALLOC_STACK_BYTES ? stack_top - TEYRA_ALLOC_STACK_BYTES : 0u;
    if (stack_top != 0u && stack_bottom < end && stack_top > start) {
        if (start < stack_bottom) { page_add_block(start, stack_bottom); }
        if (stack_top >= end) { return; }
        start = stack_top;
    }
    page_add_block(start, end);
}
static void page_add_region(const u64 *cells, u32 index) {
    const u64 region = 4u + (u64)index * 3u;
    u64 start = cells[region];
    u64 end = start + cells[region + 1u];
    if (end <= start) { return; }
    const u64 kernel_start = cells[52];
    const u64 kernel_end = cells[53];
    if (kernel_start < kernel_end && start < kernel_end && end > kernel_start) {
        if (start < kernel_start) { page_add_after_stack(start, kernel_start, 0u, cells); }
        if (end <= kernel_end) { return; }
        start = kernel_end;
    }
    page_add_after_stack(start, end, 0u, cells);
}
static i32 page_alloc_pages(u32 pages, u64 *start) {
    if (pages == 0u) { return 0; }
    u32 index = 0;
    while (index < alloc_block_count) {
        const VPageBlock *block = &alloc_blocks[index];
        if (!block->allocated && block->pages >= pages) {
            if (start) { *start = block->start; }
            if (block->pages == pages) { alloc_blocks[index].allocated = 1u; }
            else {
                alloc_blocks[index].start += (u64)pages * TEYRA_ALLOC_PAGE_BYTES;
                alloc_blocks[index].pages -= pages;
            }
            return 1;
        }
        index += 1u;
    }
    return 0;
}
static void page_release_pages(u64 start, u32 pages) {
    if (pages == 0u) { return; }
    u32 index = 0;
    while (index < alloc_block_count) {
        if (!alloc_blocks[index].allocated && alloc_blocks[index].pages == 0u) {
            alloc_blocks[index].start = start; alloc_blocks[index].pages = pages; return;
        }
        index += 1u;
    }
    if (alloc_block_count < TEYRA_ALLOC_MAX_BLOCKS) {
        alloc_blocks[alloc_block_count].start = start;
        alloc_blocks[alloc_block_count].pages = pages;
        alloc_blocks[alloc_block_count].allocated = 0;
        alloc_block_count += 1u;
    }
}
static VAllocRecord *record_find(u64 header) {
    u32 index = 0;
    while (index < alloc_record_count) {
        if (alloc_records[index].allocated && alloc_records[index].header == header) { return &alloc_records[index]; }
        index += 1u;
    }
    return (VAllocRecord *)0;
}
static VAllocRecord *record_new(u64 header, u64 start, u32 pages) {
    u32 index = 0;
    while (index < alloc_record_count) {
        if (!alloc_records[index].allocated) {
            alloc_records[index].header = header; alloc_records[index].start = start;
            alloc_records[index].pages = pages; alloc_records[index].allocated = 1u;
            return &alloc_records[index];
        }
        index += 1u;
    }
    if (alloc_record_count >= TEYRA_ALLOC_MAX_RECORDS) { return (VAllocRecord *)0; }
    index = alloc_record_count; alloc_record_count += 1u;
    alloc_records[index].header = header; alloc_records[index].start = start;
    alloc_records[index].pages = pages; alloc_records[index].allocated = 1u;
    return &alloc_records[index];
}
/* Page-backed managed allocation. Returns 0 on success, 1 on out-of-memory
 * and -1 on an invalid size or alignment. */
static i32 page_managed(i64 size, i64 alignment, u64 owner, VAllocHeader **header_out, u64 *payload_out) {
    if (size <= 0) { return -1; }
    if (!valid_alignment(alignment)) { return -1; }
    const u64 wanted = (u64)size;
    const u64 overhead = (u64)alignment - 1u;
    const u64 total = wanted + TEYRA_ALLOC_HEADER_BYTES + overhead;
    const u64 page_count = (total + TEYRA_ALLOC_PAGE_BYTES - 1u) / TEYRA_ALLOC_PAGE_BYTES;
    if (page_count == 0u || page_count > 4294967295u) { return 1; }
    u64 start = 0;
    if (!page_alloc_pages((u32)page_count, &start)) { return 1; }
    const u64 payload_physical = align_up_u64(start + TEYRA_ALLOC_HEADER_BYTES, (u64)alignment);
    const u64 header_physical = payload_physical - TEYRA_ALLOC_HEADER_BYTES;
    const u64 extent = start + page_count * TEYRA_ALLOC_PAGE_BYTES;
    const u64 capacity = extent - payload_physical;
    /* The ledger stores the virtual header; the block start stays physical. */
    const u64 header_address = header_physical + vr_direct_map_base;
    const u64 payload = payload_physical + vr_direct_map_base;
    if (capacity < wanted || record_new(header_address, start, (u32)page_count) == (VAllocRecord *)0) {
        page_release_pages(start, (u32)page_count);
        return 1;
    }
    VAllocHeader *header = (VAllocHeader *)(uptr)header_address;
    header->magic = TEYRA_ALLOC_MAGIC; header->owner = owner;
    header->size = capacity; header->generation = 0u;
    memset((void *)(uptr)payload, 0, (usize)wanted);
    alloc_used_pages += page_count;
    if (header_out) { *header_out = header; }
    if (payload_out) { *payload_out = payload; }
    return 0;
}
static i32 static_managed(i64 size, i64 alignment, u64 owner, VAllocHeader **header_out, u64 *payload_out) {
    if (size <= 0) { return -1; }
    if (!valid_alignment(alignment)) { return -1; }
    if (!static_arena_initialized) { return -2; }
    const u64 cursor = align_up_u64(static_arena_cursor, 8u);
    const u64 payload = align_up_u64(cursor + TEYRA_ALLOC_HEADER_BYTES, (u64)alignment);
    const u64 end = payload + (u64)size;
    if (end > static_arena_limit) { return 1; }
    const u64 header_address = payload - TEYRA_ALLOC_HEADER_BYTES;
    VAllocHeader *header = (VAllocHeader *)(uptr)header_address;
    header->magic = TEYRA_ALLOC_MAGIC; header->owner = owner;
    header->size = (u64)size; header->generation = 0u;
    static_arena_cursor = end;
    memset((void *)(uptr)payload, 0, (usize)size);
    if (header_out) { *header_out = header; }
    if (payload_out) { *payload_out = payload; }
    return 0;
}
static i32 managed_allocate(i64 size, i64 alignment, u64 owner, VAllocHeader **header_out, u64 *payload_out) {
    if (owner == TEYRA_ALLOC_OWNER_PAGE) {
        if (!page_allocator_initialized) { return -2; }
        return page_managed(size, alignment, owner, header_out, payload_out);
    }
    if (owner == TEYRA_ALLOC_OWNER_STATIC) { return static_managed(size, alignment, owner, header_out, payload_out); }
    return -1;
}
static void header_release(VAllocHeader *header) {
    if (header == (VAllocHeader *)0) { return; }
    const u64 address = (u64)(uptr)header;
    header->magic = 0u;
    if (header->owner == TEYRA_ALLOC_OWNER_PAGE) {
        VAllocRecord *record = record_find(address);
        if (record != (VAllocRecord *)0) {
            const u64 start = record->start; const u32 pages = record->pages;
            record->allocated = 0u;
            if (alloc_used_pages >= pages) { alloc_used_pages -= pages; }
            page_release_pages(start, pages);
        }
    }
}
static i32 box_valid(u64 handle, VAllocHeader **found) {
    if (handle == 0u) { return 0; }
    const u64 header_address = handle - TEYRA_ALLOC_HEADER_BYTES;
    VAllocHeader *header = (VAllocHeader *)(uptr)header_address;
    if (header->magic != TEYRA_ALLOC_MAGIC) { return 0; }
    if (header->owner == TEYRA_ALLOC_OWNER_PAGE) {
        if (!page_allocator_initialized) { return 0; }
        VAllocRecord *record = record_find(header_address);
        const u64 physical = handle >= vr_direct_map_base ? handle - vr_direct_map_base : handle;
        if (record == (VAllocRecord *)0 || record->start + (u64)record->pages * TEYRA_ALLOC_PAGE_BYTES <= physical) { return 0; }
        if (handle != header_address + TEYRA_ALLOC_HEADER_BYTES) { return 0; }
    } else if (header->owner == TEYRA_ALLOC_OWNER_STATIC) {
        if (!static_arena_initialized) { return 0; }
        if (header_address < static_arena_base || handle >= static_arena_limit) { return 0; }
        if (handle != header_address + TEYRA_ALLOC_HEADER_BYTES) { return 0; }
    } else { return 0; }
    if (found) { *found = header; }
    return 1;
}
static VArenaState *arena_find(u64 id) {
    u32 index = 0;
    while (index < TEYRA_ALLOC_MAX_ARENAS) {
        if (alloc_arenas[index].open && alloc_arenas[index].id == id) { return &alloc_arenas[index]; }
        index += 1u;
    }
    return (VArenaState *)0;
}
static VArenaState *arena_slot(u64 id, u64 base, u64 size, u32 page_owned) {
    u32 index = 0;
    while (index < TEYRA_ALLOC_MAX_ARENAS) {
        if (!alloc_arenas[index].open) {
            alloc_arenas[index].open = 1u; alloc_arenas[index].page_owned = page_owned;
            alloc_arenas[index].id = id; alloc_arenas[index].base = base;
            alloc_arenas[index].size = size; alloc_arenas[index].cursor = base;
            alloc_arenas[index].limit = base + size; return &alloc_arenas[index];
        }
        index += 1u;
    }
    return (VArenaState *)0;
}
u64 vr_page_allocator_init(const u64 *boot) {
    if (page_allocator_initialized) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (boot == (const u64 *)0) { vr_fail(TEYRA_TRAP_BOOT_INVALID); }
    if (boot[0] != TEYRA_ALLOC_BOOT_MAGIC || boot[1] != TEYRA_ALLOC_BOOT_VERSION || boot[2] > TEYRA_ALLOC_REGION_LIMIT || boot[2] > TEYRA_ALLOC_BOOT_CELLS) {
        vr_fail(TEYRA_TRAP_BOOT_INVALID);
    }
    alloc_block_count = 0u; alloc_record_count = 0u;
    const u64 count = boot[2];
    u32 index = 0;
    while (index < count) {
        const i32 kind = (i32)boot[4u + (u64)index * 3u + 2u];
        if (kind == TEYRA_ALLOC_REGION_USABLE) { page_add_region(boot, index); }
        index += 1u;
    }
    u32 blocks = 0; index = 0;
    while (index < alloc_block_count) { if (!alloc_blocks[index].allocated && alloc_blocks[index].pages != 0u) { blocks += 1u; } index += 1u; }
    if (blocks == 0u) { vr_fail(TEYRA_TRAP_BOOT_INVALID); }
    page_allocator_initialized = 1u;
    return TEYRA_ALLOC_OWNER_PAGE;
}
u64 vr_static_arena_token(void) { return static_arena_initialized ? TEYRA_ALLOC_OWNER_STATIC : 0u; }
void vr_static_arena_init(void *start, u64 length) {
    if (static_arena_initialized) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (start == (void *)0 || length < 64u) { vr_fail(TEYRA_TRAP_BOOT_INVALID); }
    static_arena_base = (u64)(uptr)start;
    static_arena_cursor = align_up_u64(static_arena_base, 8u);
    static_arena_limit = static_arena_base + length;
    static_arena_initialized = 1u;
}
void vr_allocator_allocate(VAllocation *out, i64 allocator, i64 size, i64 alignment) {
    if (allocator != (i64)TEYRA_ALLOC_OWNER_PAGE) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (!page_allocator_initialized) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    VAllocHeader *header = (VAllocHeader *)0; u64 payload = 0;
    const i32 status = page_managed(size, alignment, TEYRA_ALLOC_OWNER_PAGE, &header, &payload);
    if (status == -1) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    if (status != 0) { vr_fail(4); }
    if (out) { out->address = payload; out->size = header->size; out->owner = TEYRA_ALLOC_OWNER_PAGE; }
}
i32 vr_allocator_try_allocate(i64 allocator, i64 size, i64 alignment) {
    if (allocator != (i64)TEYRA_ALLOC_OWNER_PAGE) { return 5; }
    if (!page_allocator_initialized) { return 4; }
    if (size <= 0) { return 3; }
    if (!valid_alignment(alignment)) { return 2; }
    VAllocHeader *header = (VAllocHeader *)0; u64 payload = 0;
    const i32 status = page_managed(size, alignment, TEYRA_ALLOC_OWNER_PAGE, &header, &payload);
    if (status != 0) { clear_allocation(&alloc_last); return 1; }
    alloc_last.address = payload; alloc_last.size = header->size; alloc_last.owner = TEYRA_ALLOC_OWNER_PAGE;
    return 0;
}
void vr_allocator_last_allocation(VAllocation *out) { if (out) { *out = alloc_last; } }
void vr_allocator_release(i64 allocator, const VAllocation *allocation) {
    if (allocator != (i64)TEYRA_ALLOC_OWNER_PAGE || !page_allocator_initialized || allocation == (const VAllocation *)0) {
        vr_fail(TEYRA_TRAP_ALLOC_STATE);
    }
    if (allocation->owner >= TEYRA_ALLOC_OWNER_ARENA) { return; }
    if (allocation->owner != TEYRA_ALLOC_OWNER_PAGE || allocation->address == 0u) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    const u64 header_address = allocation->address - TEYRA_ALLOC_HEADER_BYTES;
    VAllocHeader *header = (VAllocHeader *)(uptr)header_address;
    if (header->magic != TEYRA_ALLOC_MAGIC || header->owner != TEYRA_ALLOC_OWNER_PAGE) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    VAllocRecord *record = record_find(header_address);
    const u64 physical = allocation->address >= vr_direct_map_base ? allocation->address - vr_direct_map_base : allocation->address;
    if (record == (VAllocRecord *)0 || record->start + (u64)record->pages * TEYRA_ALLOC_PAGE_BYTES <= physical) {
        vr_fail(TEYRA_TRAP_ALLOC_STATE);
    }
    header_release(header);
}
i64 vr_allocator_box_new(const void *value, i64 owner, i64 bytes) {
    if (bytes <= 0) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    if (value == (const void *)0) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    if (owner != (i64)TEYRA_ALLOC_OWNER_PAGE && owner != (i64)TEYRA_ALLOC_OWNER_STATIC) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    VAllocHeader *header = (VAllocHeader *)0; u64 payload = 0;
    const i32 status = managed_allocate(bytes, 8, (u64)owner, &header, &payload);
    if (status == -2) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    if (status != 0) { vr_fail(4); }
    memcpy((void *)(uptr)payload, value, (usize)bytes);
    return (i64)payload;
}
i64 vr_static_arena_box_new(const void *value, i64 bytes) {
    if (!static_arena_initialized) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    if (bytes <= 0) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    if (value == (const void *)0) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    VAllocHeader *header = (VAllocHeader *)0; u64 payload = 0;
    const i32 status = static_managed(bytes, 8, TEYRA_ALLOC_OWNER_STATIC, &header, &payload);
    if (status != 0) { vr_fail(4); }
    memcpy((void *)(uptr)payload, value, (usize)bytes);
    return (i64)payload;
}
i32 vr_allocator_box_check(i64 handle) { return box_valid((u64)handle, (VAllocHeader **)0) ? 1 : 0; }
void vr_allocator_box_load(void *out, i64 handle, i64 bytes) {
    VAllocHeader *header = (VAllocHeader *)0;
    if (!box_valid((u64)handle, &header)) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    if (bytes < 0 || (u64)bytes > header->size) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    if (out == (void *)0 || bytes == 0) { return; }
    memcpy(out, (const void *)(uptr)(u64)handle, (usize)bytes);
}
void vr_allocator_box_store(i64 handle, const void *value, i64 bytes) {
    VAllocHeader *header = (VAllocHeader *)0;
    if (!box_valid((u64)handle, &header)) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    if (bytes <= 0 || (u64)bytes > header->size) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    if (value == (const void *)0) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    memcpy((void *)(uptr)(u64)handle, value, (usize)bytes);
}
void vr_allocator_box_drop(i64 handle) {
    VAllocHeader *header = (VAllocHeader *)0;
    if (!box_valid((u64)handle, &header)) { vr_fail(TEYRA_TRAP_BOX_INVALID); }
    header_release(header);
}
void vr_arena_open(VArena *out, i64 allocator, i64 bytes) {
    if (allocator != (i64)TEYRA_ALLOC_OWNER_PAGE) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (!page_allocator_initialized) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    if (bytes <= 0) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    const u64 page_count = ((u64)bytes + TEYRA_ALLOC_PAGE_BYTES - 1u) / TEYRA_ALLOC_PAGE_BYTES;
    if (page_count == 0u || page_count > 4294967295u) { vr_fail(4); }
    u64 start = 0;
    if (!page_alloc_pages((u32)page_count, &start)) { vr_fail(4); }
    if (alloc_next_arena_id < TEYRA_ALLOC_OWNER_ARENA) { alloc_next_arena_id = TEYRA_ALLOC_OWNER_ARENA; }
    const u64 id = alloc_next_arena_id;
    alloc_next_arena_id += 1u;
    VArenaState *state = arena_slot(id, start, page_count * TEYRA_ALLOC_PAGE_BYTES, 1u);
    if (state == (VArenaState *)0) { page_release_pages(start, (u32)page_count); vr_fail(4); }
    if (out) { out->id = id; out->cursor = state->cursor; out->limit = state->limit; }
}
void vr_arena_allocate(VAllocation *out, i64 arena, i64 size, i64 alignment) {
    if (size <= 0 || !valid_alignment(alignment)) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    VArenaState *state = arena_find((u64)arena);
    if (state == (VArenaState *)0 || !state->open) { vr_fail(TEYRA_TRAP_ARENA_CLOSED); }
    const u64 address = align_up_u64(state->cursor, (u64)alignment);
    if (address + (u64)size > state->limit) { vr_fail(4); }
    if (out) { out->address = address; out->size = (u64)size; out->owner = (u64)arena; }
    memset((void *)(uptr)address, 0, (usize)size);
    state->cursor = address + (u64)size;
}
void vr_arena_close(i64 arena) {
    VArenaState *state = arena_find((u64)arena);
    if (state == (VArenaState *)0 || !state->open) { vr_fail(TEYRA_TRAP_ARENA_CLOSED); }
    state->open = 0u;
    if (state->page_owned) { page_release_pages(state->base, (u32)(state->size / TEYRA_ALLOC_PAGE_BYTES)); }
}
/* Kernel page-frame allocation. Pages come from the same first-fit boot map
 * as the root allocator, but they are returned as physical addresses because
 * the caller installs them in page tables or hands them to a device. The
 * direct map is the only CPU view of such a frame. */
i32 vr_kernel_frame_alloc(u64 *physical) {
    if (!page_allocator_initialized) { return 0; }
    u64 start = 0;
    if (!page_alloc_pages(1u, &start)) { return 0; }
    alloc_used_pages += 1u;
    if (physical) { *physical = start; }
    return 1;
}
i32 vr_kernel_frame_free(u64 physical) {
    if (!page_allocator_initialized || physical == 0u || (physical & (TEYRA_ALLOC_PAGE_BYTES - 1u)) != 0u) { return 0; }
    page_release_pages(physical, 1u);
    return 1;
}
u64 vr_kernel_direct_map_base(void) { return vr_direct_map_base; }
u64 vr_kernel_used_pages(void) { return alloc_used_pages; }

void vr_static_arena_arena(VArena *out, i64 token, i64 bytes) {
    if (token != (i64)TEYRA_ALLOC_OWNER_STATIC) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (!static_arena_initialized) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    if (bytes <= 0) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    const u64 start = align_up_u64(static_arena_cursor, 8u);
    if (start + (u64)bytes > static_arena_limit) { vr_fail(4); }
    static_arena_cursor = start + (u64)bytes;
    if (alloc_next_arena_id < TEYRA_ALLOC_OWNER_ARENA) { alloc_next_arena_id = TEYRA_ALLOC_OWNER_ARENA; }
    const u64 id = alloc_next_arena_id; alloc_next_arena_id += 1u;
    VArenaState *state = arena_slot(id, start, (u64)bytes, 0u);
    if (state == (VArenaState *)0) { vr_fail(4); }
    if (out) { out->id = id; out->cursor = state->cursor; out->limit = state->limit; }
}
#endif

static void *vr_alloc(usize size, usize alignment) {
#if defined(TEYRA_FREESTANDING_PROFILE)
    if (size == 0) { return (void *)0; }
    if (size > 2147483647u) { vr_fail(4); }
    if (alignment < 8) { alignment = 8; }
    if (alignment > 4096 || (alignment & (alignment - 1)) != 0) { vr_fail(TEYRA_TRAP_INVALID_ARGUMENT); }
    u64 owner = TEYRA_ALLOC_OWNER_PAGE;
    if (!page_allocator_initialized) {
        if (!static_arena_initialized) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
        owner = TEYRA_ALLOC_OWNER_STATIC;
    }
    VAllocHeader *header = (VAllocHeader *)0; u64 payload = 0;
    const i32 status = managed_allocate((i64)size, (i64)alignment, owner, &header, &payload);
    if (status == -2) { vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED); }
    if (status != 0) { vr_fail(4); }
    return (void *)(uptr)payload;
#else
#if TEYRA_FREESTANDING64_ARENA_BYTES == 0
    (void)size; (void)alignment; vr_fail(TEYRA_TRAP_ALLOC_UNINITIALIZED);
#else
    if (alignment < 8) { alignment = 8; }
    const usize aligned = (usize)((arena_used + alignment - 1) & ~(alignment - 1));
    if (aligned > TEYRA_FREESTANDING64_ARENA_BYTES || size > TEYRA_FREESTANDING64_ARENA_BYTES - aligned) {
        vr_fail(4);
    }
    void *result = arena + aligned; arena_used = aligned + size;
    memset(result, 0, size); return result;
#endif
#endif
}
static void vr_free(void *address) {
#if defined(TEYRA_FREESTANDING_PROFILE)
    if (address == (void *)0) { return; }
    VAllocHeader *header = (VAllocHeader *)(void *)((u8 *)address - TEYRA_ALLOC_HEADER_BYTES);
    if (header->magic != TEYRA_ALLOC_MAGIC) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    if (header->owner == TEYRA_ALLOC_OWNER_STATIC || header->owner >= TEYRA_ALLOC_OWNER_ARENA) {
        header->magic = 0u;
        return;
    }
    if (header->owner != TEYRA_ALLOC_OWNER_PAGE) { vr_fail(TEYRA_TRAP_ALLOC_STATE); }
    const u64 header_address = (u64)(uptr)header;
    VAllocRecord *record = record_find(header_address);
    const u64 physical = (u64)(uptr)address >= vr_direct_map_base ? (u64)(uptr)address - vr_direct_map_base : (u64)(uptr)address;
    if (record == (VAllocRecord *)0 || record->start + (u64)record->pages * TEYRA_ALLOC_PAGE_BYTES <= physical) {
        vr_fail(TEYRA_TRAP_ALLOC_STATE);
    }
    header_release(header);
#else
    (void)address;
#endif
}

static VStr *str_new(u32 len) {
    VStr *text = (VStr *)vr_alloc(sizeof(VStr), 8);
    text->len = len; text->pad = 0; text->data = len ? (u16 *)vr_alloc((usize)len * sizeof(u16), 8) : (u16 *)0;
    return text;
}
VStr *vr_str_new(const u16 *data, u64 len) {
    if (len > 2147483647u) { vr_fail(4); }
    VStr *text = str_new((u32)len);
    if (len && data) { memcpy(text->data, data, (usize)len * sizeof(u16)); }
    return text;
}
VStr *vr_str_clone(const VStr *source) {
    if (!source) { return (VStr *)0; }
    return vr_str_new(source->data, source->len);
}
VStr *vr_str_literal(const VStr *source) { return vr_str_clone(source); }
void vr_str_drop(VStr *value) { vr_free(value); }
VStr *vr_str_concat(const VStr *left, const VStr *right) {
    if (!left || !right) { vr_fail(1); }
    if ((u64)left->len + (u64)right->len > 2147483647u) { vr_fail(4); }
    VStr *result = str_new(left->len + right->len);
    memcpy(result->data, left->data, (usize)left->len * sizeof(u16));
    memcpy(result->data + left->len, right->data, (usize)right->len * sizeof(u16));
    return result;
}
VStr *vr_text_concat_parts(const VStr *const *parts, u64 count) {
    if (!parts && count) { vr_fail(1); }
    u64 total = 0; u64 index = 0;
    while (index < count) {
        const VStr *part = parts[index];
        if (!part) { vr_fail(1); }
        if ((u64)part->len + total > 2147483647u) { vr_fail(4); }
        total += part->len; index += 1;
    }
    VStr *result = str_new((u32)total); u32 offset = 0; index = 0;
    while (index < count) {
        const VStr *part = parts[index];
        if (part->len) { memcpy(result->data + offset, part->data, (usize)part->len * sizeof(u16)); offset += part->len; }
        index += 1;
    }
    return result;
}
i32 vr_str_len(const VStr *value) { if (!value) { return 0; } return (i32)value->len; }
i32 vr_str_eq(const VStr *left, const VStr *right) {
    if (left == right) { return 1; }
    if (!left || !right || left->len != right->len) { return 0; }
    return memcmp(left->data, right->data, (usize)left->len * sizeof(u16)) == 0;
}
i32 vr_str_eq_units(const VStr *text, const u16 *units, u64 length) {
    if (!text || !units || text->len != length) { return 0; }
    return memcmp(text->data, units, (usize)length * sizeof(u16)) == 0;
}
i32 vr_str_compare(const VStr *left, const VStr *right) {
    if (!left || !right) { return left ? 1 : (right ? -1 : 0); }
    u32 index = 0; const u32 limit = left->len < right->len ? left->len : right->len;
    while (index < limit) {
        if (left->data[index] != right->data[index]) { return left->data[index] < right->data[index] ? -1 : 1; }
        index += 1;
    }
    return left->len == right->len ? 0 : (left->len < right->len ? -1 : 1);
}
VStr *vr_text_concat(const VArr *parts) {
    if (!parts) { vr_fail(1); }
    u64 total = 0; u32 index = 0;
    while (index < parts->len) {
        const VStr *part = *(VStr *const *)(parts->data + (usize)index * parts->width);
        total += part ? part->len : 0; if (total > 2147483647u) { vr_fail(4); } index += 1;
    }
    VStr *result = str_new((u32)total); u32 offset = 0; index = 0;
    while (index < parts->len) {
        const VStr *part = *(VStr *const *)(parts->data + (usize)index * parts->width);
        if (part && part->len) { memcpy(result->data + offset, part->data, (usize)part->len * sizeof(u16)); offset += part->len; }
        index += 1;
    }
    return result;
}
VStr *vr_text_from_units(const VArr *units) {
    if (!units || units->width != 8 || units->len > 2147483647u) { vr_fail(1); }
    VStr *result = str_new((u32)units->len); u64 index = 0;
    while (index < units->len) {
        const u64 cell = *(const u64 *)(units->data + (usize)index * 8);
        result->data[index] = (u16)cell; index += 1;
    }
    return result;
}
VStr *vr_str_get(const VStr *value, i32 index) {
    if (!value || index < 0 || (u32)index >= value->len) { return (VStr *)0; }
    VStr *result = str_new(1); result->data[0] = value->data[index]; return result;
}
i32 vr_str_code_unit(const VStr *value) { if (!value || value->len != 1) { vr_fail(6); } return (i32)value->data[0]; }
void vr_str_set_code_unit(VStr *value, i32 index, i32 unit) {
    if (!value || index < 0 || (u32)index >= value->len || unit < 0 || unit > 65535) { vr_fail(3); }
    value->data[index] = (u16)unit;
}
void vr_str_set(VStr *value, i32 index, const VStr *unit) {
    if (!value || !unit || unit->len != 1 || index < 0 || (u32)index >= value->len) { vr_fail(3); }
    value->data[index] = unit->data[0];
}

VArr *vr_arr_new(const void *data, u64 len, u64 width, VClone clone, VDrop drop) {
    if (len > 2147483647u || width == 0 || width > 1048576u) { vr_fail(4); }
    VArr *array = (VArr *)vr_alloc(sizeof(VArr), 8);
    array->len = len; array->cap = len; array->width = width;
    array->clone = clone; array->drop = drop;
    array->data = (u8 *)vr_alloc((usize)len * (usize)width, 8);
    if (len && data) { memcpy(array->data, data, (usize)len * (usize)width); }
    return array;
}
static void array_grow(VArr *array, u64 required) {
    if (required <= array->cap) { return; }
    u64 capacity = array->cap ? array->cap : 8; while (capacity < required) { capacity *= 2; }
    u8 *data = (u8 *)vr_alloc((usize)capacity * array->width, 8);
    memcpy(data, array->data, (usize)array->len * array->width);
    array->data = data; array->cap = capacity;
}
void vr_arr_reserve(VArr *array, i32 required) { if (!array || required < 0) { vr_fail(4); } array_grow(array, (u64)required); }
i32 vr_arr_capacity(const VArr *array) { return array ? (i32)array->cap : 0; }
i32 vr_arr_len(const VArr *array) { return array ? (i32)array->len : 0; }
void *vr_arr_at(const VArr *array, i32 index) {
    if (!array || index < 0 || (u32)index >= array->len) { vr_fail(3); }
    return array->data + (usize)index * array->width;
}
void vr_arr_push(VArr *array, const void *value) {
    if (!array || !value) { vr_fail(4); }
    array_grow(array, array->len + 1);
    memcpy(array->data + (usize)array->len * array->width, value, array->width);
    array->len += 1;
}
void vr_arr_append(VArr *array, VArr *values) {
    if (!array || !values || array->width != values->width) { vr_fail(4); }
    array_grow(array, array->len + values->len);
    memcpy(array->data + (usize)array->len * array->width, values->data, (usize)values->len * values->width);
    array->len += values->len;
}
void vr_arr_append_all(VArr *array, VArr *values) { vr_arr_append(array, values); }
void vr_arr_clear(VArr *array) {
    if (!array) { return; }
    if (array->drop) { u64 index = 0; void *context[3] = {0, 0, 0}; while (index < array->len) { array->drop(array->data + (usize)index * array->width, context); index += 1; } }
    array->len = 0;
}
void vr_arr_swap(VArr *array, i32 left, i32 right) {
    if (!array || left < 0 || right < 0 || (u32)left >= array->len || (u32)right >= array->len) { vr_fail(3); }
    u8 *a = array->data + (usize)left * array->width; u8 *b = array->data + (usize)right * array->width;
    u64 byte = 0; while (byte < array->width) { const u8 tmp = a[byte]; a[byte] = b[byte]; b[byte] = tmp; byte += 1; }
}
void vr_arr_remove(VArr *array, const void *output, i32 index) {
    if (!array || index < 0 || (u32)index >= array->len) { vr_fail(3); }
    u8 *slot = array->data + (usize)index * array->width;
    if (output) { memcpy((void *)output, slot, array->width); }
    memmove(slot, slot + array->width, (usize)(array->len - index - 1) * array->width);
    array->len -= 1;
}
VArr *vr_arr_splice(VArr *array, i32 start, i32 count, VArr *inserted) {
    if (!array || !inserted || array->width != inserted->width || start < 0 || count < 0 || (u32)start > array->len || (u32)count > array->len - (u32)start) { vr_fail(3); }
    VArr *removed = vr_arr_new(array->data + (usize)start * array->width, (u64)count, array->width, array->clone, array->drop);
    const u64 removed_end = (u64)start + (u64)count; const u64 tail = array->len - removed_end;
    u8 *scratch = (u8 *)vr_alloc((usize)tail * array->width, 8);
    memcpy(scratch, array->data + (usize)removed_end * array->width, (usize)tail * array->width);
    array->len = (u64)start;
    array_grow(array, (u64)start + inserted->len + tail);
    memcpy(array->data + (usize)start * array->width, inserted->data, (usize)inserted->len * array->width);
    memcpy(array->data + (usize)(start + inserted->len) * array->width, scratch, (usize)tail * array->width);
    array->len = (u64)start + inserted->len + tail;
    return removed;
}
VArr *vr_arr_clone_in(const VArr *source, void *context) {
    if (!source) { return (VArr *)0; }
    VArr *copy = vr_arr_new((const void *)0, source->len, source->width, source->clone, source->drop);
    u64 index = 0;
    if (source->clone) { while (index < source->len) { source->clone(context, source->data + (usize)index * source->width, copy->data + (usize)index * source->width); index += 1; } }
    else { memcpy(copy->data, source->data, (usize)source->len * source->width); }
    return copy;
}
VArr *vr_arr_clone(const VArr *source) { void *context[3] = {0, 0, 0}; return vr_arr_clone_in(source, context); }
void vr_arr_drop_in(VArr *array, void *context) {
    if (!array) { return; }
    if (array->drop) { u64 index = 0; while (index < array->len) { array->drop(context, array->data + (usize)index * array->width); index += 1; } }
    vr_free(array);
}
void vr_arr_drop(VArr *array) { void *context[3] = {0, 0, 0}; vr_arr_drop_in(array, context); }
void vr_clone_finish(void *context) { (void)context; }
void vr_drop_finish(void *context) { (void)context; }

/* Erased boxes own a VType descriptor emitted as {i64 bytes, clone, drop}. */
typedef struct { const VType *type; uptr drop_next; _Alignas(8) u8 data[]; } VBox;
void *vr_box_new(const VType *type) {
    if (!type || !type->clone || !type->drop || type->width > 0x7fffffff) { vr_fail(4); }
    VBox *box = (VBox *)vr_alloc(__builtin_offsetof(VBox, data) + type->width, 8);
    box->type = type; return box->data;
}
void *vr_box_clone_in(const void *data, const VType *type, void *context) {
    if (!data) { return (void *)0; }
    void *copy = vr_box_new(type); type->clone(context, data, copy); return copy;
}
void vr_box_drop_in(void *data, void *context) {
    if (!data) { return; }
    VBox *box = (VBox *)((u8 *)data - __builtin_offsetof(VBox, data));
    box->type->drop(context, data);
}
void vr_box_forget(void *data) { (void)data; }

typedef struct { const VType *type; u32 strong; u32 weak; i32 borrowed; u32 pad; } VShared;
void *vr_shared_new(const VType *type) {
    VShared *shared = (VShared *)vr_alloc(sizeof(VShared) + type->width, 8);
    shared->type = type; shared->strong = 1; shared->weak = 1; shared->borrowed = 0; return shared;
}
void *vr_shared_data(VShared *shared) { if (!shared || !shared->strong) { vr_fail(12); } return (void *)(shared + 1); }
void *vr_shared_clone(VShared *shared) { if (shared) { if (!shared->strong) { vr_fail(12); } shared->strong += 1; } return shared; }
void *vr_shared_clone_in(VShared *shared, void *context) { (void)context; return vr_shared_clone(shared); }
void *vr_weak_clone(VShared *shared) { if (shared) { shared->weak += 1; } return shared; }
void *vr_weak_clone_in(VShared *shared, void *context) { (void)context; return vr_weak_clone(shared); }
void *vr_weak_upgrade(VShared *shared) { return shared && shared->strong ? vr_shared_clone(shared) : (void *)0; }
void vr_weak_drop(VShared *shared) { if (shared) { shared->weak -= 1; } }
void vr_weak_drop_in(VShared *shared, void *context) { (void)context; vr_weak_drop(shared); }
void vr_shared_drop_in(VShared *shared, void *context) {
    if (!shared) { return; }
    shared->strong -= 1;
    if (!shared->strong) { shared->type->drop(context, (void *)(shared + 1)); shared->weak -= 1; }
    if (!shared->weak) { vr_free(shared); }
}
void vr_shared_drop(VShared *shared) { void *context[3] = {0, 0, 0}; vr_shared_drop_in(shared, context); }
void *vr_shared_borrow(VShared *shared, i32 writing) { if (!shared || !shared->strong || (writing && shared->borrowed)) { vr_fail(11); } shared->borrowed = writing ? -1 : shared->borrowed + 1; return (void *)(shared + 1); }
void vr_shared_end(VShared *shared, i32 writing) { if (!shared) { return; } shared->borrowed = writing ? 0 : shared->borrowed - 1; }

/* Task and execution-context runtime: a single-thread registry. A freestanding
 * profile has no wall clock or event source, so waiting returns failure rather
 * than pretending to make progress. */
typedef struct TaskNode { u64 id; void (*step)(void *); void *environment; struct TaskNode *next; i32 ready; i32 cancelled; } TaskNode;
static TaskNode *tasks;
static u64 next_identity = 1;
static u64 current_task;
u64 vr_context_key(void) { return next_identity++; }
u64 vr_context_type_key(const VType *type) { return (u64)(uptr)type | 1u; }
u64 vr_context_type_local_key(const VType *type) { return (u64)(uptr)type | 2u; }
u64 vr_context_type_sync_key(const VType *type) { return (u64)(uptr)type | 4u; }
void vr_context_enter(void *frame, u64 id, void *cell) { (void)frame; (void)id; (void)cell; }
void vr_context_leave(void *frame) { (void)frame; }
void *vr_context_lookup(u64 id, const VType *type) { (void)id; (void)type; return (void *)0; }
void vr_context_assign(u64 id, const VType *type, const void *value) { (void)id; (void)type; (void)value; }
i32 vr_context_init_default(u64 id, void *cell, const VType *type, void *body) { (void)id; (void)cell; (void)type; (void)body; return 0; }
i32 vr_context_clear_default(u64 id) { (void)id; return 0; }
void vr_execution_enter(void *frame, void *capture) { (void)frame; (void)capture; }
void vr_execution_leave(void *frame) { (void)frame; }
void *vr_execution_capture(void *frame, void *callback) { (void)frame; (void)callback; return (void *)0; }
i32 vr_execution_can_run(void) { return 1; }
void vr_task_construct_enter(void) {}
void vr_task_construct_leave(void) {}
u64 vr_task_spawn(const VType *type, const void *callback) {
    if (!type || !callback) { vr_fail(15); }
    TaskNode *node = (TaskNode *)vr_alloc(sizeof(TaskNode), 8);
    node->id = vr_context_key(); node->step = (void (*)(void *))callback; node->environment = (void *)0;
    node->ready = 1; node->cancelled = 0; node->next = tasks; tasks = node; return node->id;
}
u64 vr_task_spawn_step(const VType *type, const void *callback) { return vr_task_spawn(type, callback); }
u64 vr_task_current(void) { return current_task; }
u64 vr_task_trigger(void) { return 0; }
i32 vr_task_ready(void) { TaskNode *node = tasks; while (node) { if (node->ready && !node->cancelled) { return 1; } node = node->next; } return 0; }
i32 vr_task_pending(u64 id) { TaskNode *node = tasks; while (node) { if (node->id == id) { return !node->cancelled; } node = node->next; } return 0; }
i32 vr_task_wake(u64 id) { TaskNode *node = tasks; while (node) { if (node->id == id) { node->ready = 1; return 1; } node = node->next; } return 0; }
i32 vr_task_cancel(u64 id) { TaskNode *node = tasks; while (node) { if (node->id == id) { node->cancelled = 1; return 1; } node = node->next; } return 0; }
u64 vr_task_on_finish(u64 id, const VType *type, const void *callback) { (void)id; (void)type; (void)callback; return 0; }
i32 vr_task_remove_finish(u64 id, u64 registration) { (void)id; (void)registration; return 0; }
i32 vr_task_observe(const VType *type, void *body) { (void)type; (void)body; return 0; }
i32 vr_task_run(i32 limit) {
    i32 ran = 0;
    while (ran < limit) {
        TaskNode *node = tasks;
        while (node && (!node->ready || node->cancelled)) { node = node->next; }
        if (!node) { break; }
        node->ready = 0; const u64 previous = current_task; current_task = node->id;
        if (node->step) { node->step(node->environment); }
        current_task = previous; ran += 1;
    }
    return ran;
}
i32 vr_task_deadline(u64 deadline) { (void)deadline; return 0; }
i32 vr_task_wait(void) { return 0; }
u64 vr_time_monotonic(void) { return 0; }
u64 vr_time_unix_millis(void) { return 0; }

/* File and process helpers fail closed: a freestanding profile has no host
 * filesystem or process syscall contract. The symbols exist so a program that
 * references them links and receives a deterministic error instead of an
 * unresolved external. */
static void result_text_error(VResult *out, const VStr *message) {
    memset(out, 0, sizeof(*out)); out->tag = 1; out->payload.text = vr_str_clone(message);
}
void vr_process_run(VStr *program, VArr *arguments, VResult *out) {
    (void)program; (void)arguments; static const u16 text[] = {'f','r','e','e','s','t','a','n','d','i','n','g',' ','p','r','o','c','e','s','s',' ','u','n','a','v','a','i','l','a','b','l','e'};
    VStr message = {29, 0, (u16 *)text}; result_text_error(out, &message);
}
void vr_print_int(i32 value) { (void)value; }
void vr_print_float(double value) { (void)value; }
void vr_print_bool(i32 value) { (void)value; }
void vr_print_string(const VStr *value) { (void)value; }
void vr_eprint_string(const VStr *value) { (void)value; }
void vr_print_array(const VArr *value) { (void)value; }
/* IEEE-754 binary64 to i32 without soft-float helpers.
 *
 * The freestanding profiles link no compiler-rt/libgcc. On a soft-float ARM
 * target both double comparisons and a plain double-to-int cast lower to
 * __gedf2/__ledf2/__aeabi_d2iz. Inspect the bit pattern instead: the bounds
 * check and truncation use only integer shifts, so no external helper is
 * reachable. NaN and infinities trap, values outside [-2^31, 2^31) trap, and
 * in-range fractional values truncate toward zero. */
i32 vr_float_to_int(double value) {
    union { double number; u64 bits; } representation;
    representation.number = value;
    const u64 bits = representation.bits;
    const u32 exponent = (u32)((bits >> 52) & 0x7FFu);
    const u64 fraction = bits & 0x000FFFFFFFFFFFFFull;
    const u32 negative = (u32)(bits >> 63);
    if (exponent == 0x7FFu) { vr_fail(5); }          /* NaN or infinity */
    if (exponent < 1023u) { return 0; }               /* |value| < 1 */
    if (exponent > 1054u) { vr_fail(5); }             /* |value| >= 2^31 */
    const u64 mantissa = fraction | (1ull << 52);
    if (exponent == 1054u && (negative == 0u || mantissa != (1ull << 52))) { vr_fail(5); }
    const u64 magnitude = mantissa >> (1075u - exponent);
    const u32 result = (u32)magnitude;
    return negative ? (i32)(0u - result) : (i32)result;
}
i32 vr_state(void *value, i32 next) { (void)value; (void)next; return 0; }
void vr_set_state(void *value, i32 state) { (void)value; (void)state; }
void vr_set_host(void *host) { (void)host; }
void *vr_fixed_at(void *value, i32 index, u64 stride, u64 length) { (void)value; (void)index; (void)stride; (void)length; return (void *)0; }
void vr_runtime_end(void) { arena_used = 0u; }
void vr_test_memory_begin(void) {}
void vr_test_memory_end(void) {}
i64 vr_test_memory_allocations(void) { return 0; }
i64 vr_test_memory_live(void) { return 0; }
i64 vr_test_memory_string_clones(void) { return 0; }
i64 vr_test_memory_array_clones(void) { return 0; }
void vr_test_memory_strings_begin(void) {}
void vr_test_memory_strings_end(void) {}
void vr_test_memory_arrays_begin(void) {}
void vr_test_memory_arrays_end(void) {}
