/* KERNEL-01 allocator runtime host test.
 *
 * The 32-bit freestanding runtime is included with TEYRA_RUNTIME_HOST_TEST so
 * its fixed-width allocator state can be exercised on the build host. Only the
 * allocator, Box, Arena and trap paths are used; no VStr/VArr layout is
 * assumed. Trapping children exit with the runtime failure code.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEYRA_RUNTIME_HOST_TEST 1
#define TEYRA_FREESTANDING_PROFILE 1
#define TEYRA_FREESTANDING32_ARENA_BYTES 0
#include "../../../runtime/native/runtime_freestanding32.c"

static int failures;

static void fail(const char *message) {
    fprintf(stderr, "allocator_host_test: %s\n", message);
    failures += 1;
}

/* Each trapping operation runs in a forked child. vr_fail exits with the trap
 * code under TEYRA_RUNTIME_HOST_TEST, so the parent can assert the exact code
 * without unwinding allocator state. */
#define EXPECT_TRAP(code, statement) do { \
    const pid_t _pid = fork(); \
    if (_pid == 0) { \
        statement; \
        _exit(0); \
    } \
    int _status = 0; \
    if (_pid < 0 || waitpid(_pid, &_status, 0) != _pid) { \
        fail("could not run a trapping allocator child"); \
    } else if (!WIFEXITED(_status) || WEXITSTATUS(_status) != (code)) { \
        fprintf(stderr, "allocator_host_test: expected trap %d, got %d\n", (code), WIFEXITED(_status) ? WEXITSTATUS(_status) : -1); \
        failures += 1; \
    } \
} while (0)

static void expect(bool condition, const char *message) {
    if (!condition) { fail(message); }
}

static void boot_info(u64 *boot, u64 start, u64 length) {
    u32 index = 0;
    while (index < TEYRA_ALLOC_BOOT_CELLS) { boot[index] = 0; index += 1u; }
    boot[0] = TEYRA_ALLOC_BOOT_MAGIC;
    boot[1] = TEYRA_ALLOC_BOOT_VERSION;
    boot[2] = 1u;
    boot[4] = start;
    boot[5] = length;
    boot[6] = (u64)TEYRA_ALLOC_REGION_USABLE;
    boot[52] = 0u;
    boot[53] = 0u;
    boot[54] = 0u;
}

int main(void) {
    vr_stack_check();
    static _Alignas(4096) unsigned char heap[0x00020000]; /* 32 pages */
    u64 boot[TEYRA_ALLOC_BOOT_CELLS];
    boot_info(boot, (u64)(uptr)heap, (u64)sizeof(heap));
    boot[0] = 0u;
    EXPECT_TRAP(TEYRA_TRAP_BOOT_INVALID, vr_page_allocator_init(boot));
    boot_info(boot, (u64)(uptr)heap, (u64)sizeof(heap));
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_UNINITIALIZED, vr_allocator_allocate((VAllocation *)0, 1, 64, 8));
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_allocator_allocate((VAllocation *)0, 2, 64, 8));
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_UNINITIALIZED, vr_alloc(8u, 8u));
    {
        const u64 identity = vr_page_allocator_init(boot);
        expect(identity == TEYRA_ALLOC_OWNER_PAGE, "PageAllocator.init did not return owner 1");
    }
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_page_allocator_init(boot));

    VAllocation allocation;
    vr_allocator_allocate(&allocation, 1, 64, 8);
    expect(allocation.address != 0u, "PageAllocator.allocate returned a null address");
    expect(allocation.size >= 64u, "PageAllocator.allocate returned a short block");
    expect(allocation.owner == TEYRA_ALLOC_OWNER_PAGE, "PageAllocator.allocate returned the wrong owner");
    vr_allocator_release(1, &allocation);
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_allocator_release(1, &allocation));
    EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_allocator_release(2, &allocation));

    {
        VAllocation retry;
        const i32 status = vr_allocator_try_allocate(1, 32, 8);
        expect(status == 0, "tryAllocate failed for a valid request");
        vr_allocator_last_allocation(&retry);
        expect(retry.address != 0u, "tryAllocate did not publish its allocation");
        vr_allocator_release(1, &retry);
        expect(vr_allocator_try_allocate(1, 0, 8) == 3, "tryAllocate did not report an invalid size");
        expect(vr_allocator_try_allocate(1, 8, 3) == 2, "tryAllocate did not report an invalid alignment");
        expect(vr_allocator_try_allocate(2, 8, 8) == 5, "tryAllocate did not report an allocator mismatch");
    }
    EXPECT_TRAP(TEYRA_TRAP_INVALID_ARGUMENT, vr_allocator_allocate(&allocation, 1, 0, 8));
    EXPECT_TRAP(TEYRA_TRAP_INVALID_ARGUMENT, vr_allocator_allocate(&allocation, 1, 8, 3));

    {
        void *value = vr_alloc(16u, 8u);
        expect(value != (void *)0, "implicit allocation before init did not use the root allocator");
        vr_free(value);
        EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_free(value));
    }

    {
        u64 value = 42u;
        u64 loaded = 0u;
        const i64 handle = vr_allocator_box_new(&value, TEYRA_ALLOC_OWNER_PAGE, 8);
        expect(handle != 0, "Box.new returned a null handle");
        expect(vr_allocator_box_check(handle) == 1, "Box.check rejected a live box");
        vr_allocator_box_load(&loaded, handle, 8);
        expect(loaded == 42u, "Box.load returned the wrong value");
        const u64 replacement = 99u;
        vr_allocator_box_store(handle, &replacement, 8);
        vr_allocator_box_load(&loaded, handle, 8);
        expect(loaded == 99u, "Box.store did not replace the payload");
        vr_allocator_box_drop(handle);
        expect(vr_allocator_box_check(handle) == 0, "Box.check accepted a dropped box");
        EXPECT_TRAP(TEYRA_TRAP_BOX_INVALID, vr_allocator_box_drop(handle));
        EXPECT_TRAP(TEYRA_TRAP_BOX_INVALID, vr_allocator_box_load(&loaded, handle, 8));
        EXPECT_TRAP(TEYRA_TRAP_BOX_INVALID, vr_allocator_box_load(&loaded, 0, 8));
    }

    {
        VArena arena;
        VAllocation part;
        vr_arena_open(&arena, 1, 8192);
        expect(arena.id >= TEYRA_ALLOC_OWNER_ARENA, "Arena.open returned an invalid id");
        vr_arena_allocate(&part, (i64)arena.id, 128, 8);
        expect(part.owner == arena.id, "Arena.allocate returned the wrong owner");
        vr_allocator_release(1, &part); /* arena-owned allocation is a no-op */
        vr_arena_close((i64)arena.id);
        EXPECT_TRAP(TEYRA_TRAP_ARENA_CLOSED, vr_arena_allocate(&part, (i64)arena.id, 8, 8));
        EXPECT_TRAP(TEYRA_TRAP_ARENA_CLOSED, vr_arena_close((i64)arena.id));
    }

    {
        static u64 storage[8192]; /* 64 KiB, eight-byte aligned */
        u64 value = 7u;
        u64 loaded = 0u;
        vr_static_arena_init(storage, (u64)sizeof(storage));
        expect(vr_static_arena_token() == TEYRA_ALLOC_OWNER_STATIC, "StaticArena token was not owner 2");
        const i64 handle = vr_static_arena_box_new(&value, 8);
        expect(handle != 0, "StaticArena.box returned a null handle");
        vr_allocator_box_load(&loaded, handle, 8);
        expect(loaded == 7u, "StaticArena.box load failed");
        vr_allocator_box_drop(handle);
        EXPECT_TRAP(TEYRA_TRAP_BOX_INVALID, vr_allocator_box_drop(handle));
        VArena arena;
        vr_static_arena_arena(&arena, 2, 1024);
        VAllocation part;
        vr_arena_allocate(&part, (i64)arena.id, 64, 8);
        vr_arena_close((i64)arena.id);
        EXPECT_TRAP(4, vr_static_arena_arena(&arena, 2, 1048576));
        EXPECT_TRAP(TEYRA_TRAP_ALLOC_STATE, vr_static_arena_arena(&arena, 1, 64));
    }

    {
        VAllocation allocations[64];
        u32 count = 0u;
        while (count < 64u) {
            if (vr_allocator_try_allocate(1, 4096, 8) != 0) { break; }
            vr_allocator_last_allocation(&allocations[count]);
            count += 1u;
        }
        expect(count > 0u, "page allocator had no pages left before exhaustion");
        EXPECT_TRAP(4, vr_allocator_allocate(&allocation, 1, 4096, 8));
        u32 index = 0u;
        while (index < count) { vr_allocator_release(1, &allocations[index]); index += 1u; }
        VAllocation recovered;
        vr_allocator_allocate(&recovered, 1, 4096, 8);
        vr_allocator_release(1, &recovered);
    }

    if (failures != 0) {
        fprintf(stderr, "allocator_host_test: %d failures\n", failures);
        return 1;
    }
    printf("allocator_host_test: allocator, box, arena and traps ok\n");
    return 0;
}
