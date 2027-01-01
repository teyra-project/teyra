/* The SDK libc can be built for bulk memory even with a baseline caller.
 * Resolve just these five routines locally in an explicit MVP link.
 * malloc/free keep the platform heap and its alignment. */
#include <stddef.h>
#include <stdint.h>
extern void *malloc(size_t);
typedef struct __attribute__((packed, may_alias)) { uint64_t bits; } Lane;

void *__wrap_memset(void *dst, int value, size_t count) {
    unsigned char *out = dst;
    const unsigned char byte = (unsigned char)value;
    uint64_t fill = (uint64_t)byte * UINT64_C(0x0101010101010101);
    while (count >= 8) {
        ((Lane *)out)->bits = fill;
        out += 8;
        count -= 8;
    }
    while (count--) *out++ = byte;
    return dst;
}

void *__wrap_calloc(size_t count, size_t width) {
    if (width && count > SIZE_MAX / width) return NULL;
    size_t size = count * width;
    void *value = malloc(size);
    return value ? __wrap_memset(value, 0, size) : NULL;
}

void *__wrap_memcpy(void *dst, const void *src, size_t count) {
    unsigned char *out = dst;
    const unsigned char *in = src;
    while (count >= 8) {
        ((Lane *)out)->bits = ((const Lane *)in)->bits;
        out += 8;
        in += 8;
        count -= 8;
    }
    while (count--) *out++ = *in++;
    return dst;
}

void *__wrap_memmove(void *dst, const void *src, size_t count) {
    if ((uintptr_t)dst - (uintptr_t)src >= count) return __wrap_memcpy(dst, src, count);
    unsigned char *out = dst;
    const unsigned char *in = src;
    while (count >= 8) {
        count -= 8;
        ((Lane *)(out + count))->bits = ((const Lane *)(in + count))->bits;
    }
    while (count) {
        --count;
        out[count] = in[count];
    }
    return dst;
}

/* wasi-libc reports the allocated size for its own heap. Preserve all
 * existing bytes on growth and leave the original block intact on failure. */
extern void free(void *);
extern size_t malloc_usable_size(void *);
void *__wrap_realloc(void *old, size_t size) {
    if (!old) return malloc(size);
    if (!size) {
        free(old);
        return NULL;
    }
    const size_t capacity = malloc_usable_size(old);
    if (size <= capacity) return old;
    void *next = malloc(size);
    if (next) {
        __wrap_memcpy(next, old, capacity);
        free(old);
    }
    return next;
}
