/* Opt-in instrumentation for a single freestanding wasm32 guest. The
 * allocator boundary is above libc (and above the MVP libc shims), so a
 * successful growth counts once even when realloc moves its allocation.
 * No counter queries, checks or failure paths allocate or call the host. */
#include <stddef.h>
#include <stdint.h>

extern void *calloc(size_t, size_t);
extern void *realloc(void *, size_t);
extern void free(void *);

#define TEYRA_WASM_CHECK_ALLOCATIONS 1
static uint64_t memory_total, memory_live;
static uint64_t memory_string_clones, memory_array_clones;
static uint64_t memory_forbidden, memory_strings_forbidden, memory_arrays_forbidden;

static void memory_increment(uint64_t *counter) {
    if (*counter == UINT64_MAX) __builtin_trap();
    ++*counter;
}

static void memory_decrement(uint64_t *counter) {
    if (!*counter) __builtin_trap();
    --*counter;
}

uint64_t vr_test_memory_allocations(void) { return memory_total; }
uint64_t vr_test_memory_live(void) { return memory_live; }
uint64_t vr_test_memory_string_clones(void) { return memory_string_clones; }
uint64_t vr_test_memory_array_clones(void) { return memory_array_clones; }
void vr_test_memory_begin(void) { memory_increment(&memory_forbidden); }
void vr_test_memory_end(void) { memory_decrement(&memory_forbidden); }
void vr_test_memory_strings_begin(void) { memory_increment(&memory_strings_forbidden); }
void vr_test_memory_strings_end(void) { memory_decrement(&memory_strings_forbidden); }
void vr_test_memory_arrays_begin(void) { memory_increment(&memory_arrays_forbidden); }
void vr_test_memory_arrays_end(void) { memory_decrement(&memory_arrays_forbidden); }

void vr_test_memory_finish(void) {
    if (memory_live || memory_forbidden || memory_strings_forbidden || memory_arrays_forbidden)
        __builtin_trap();
}

void vr_test_string_clone(void) {
    if (memory_strings_forbidden) __builtin_trap();
    memory_increment(&memory_string_clones);
}

void vr_test_array_clone(void) {
    if (memory_arrays_forbidden) __builtin_trap();
    memory_increment(&memory_array_clones);
}

void *vr_memory_calloc(size_t count, size_t width) {
    if (memory_forbidden) __builtin_trap();
    void *ptr = calloc(count, width);
    if (ptr) {
        memory_increment(&memory_total);
        memory_increment(&memory_live);
    }
    return ptr;
}

void *vr_memory_realloc(void *old, size_t bytes) {
    if (memory_forbidden || !bytes) __builtin_trap();
    const int fresh = !old;
    void *ptr = realloc(old, bytes);
    if (ptr) {
        memory_increment(&memory_total);
        if (fresh) memory_increment(&memory_live);
    }
    return ptr;
}

void vr_memory_free(void *ptr) {
    if (ptr) memory_decrement(&memory_live);
    free(ptr);
}
