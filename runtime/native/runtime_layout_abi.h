/* Checked native ABI layouts for the 64-bit runtime and the planned 32-bit
   freestanding profiles. This header is compiled with -ffreestanding for each
   target; it deliberately uses compiler-provided integer widths so no libc or
   target sysroot is required.

   Runtime/native/runtime.c remains 64-bit. The 32-bit definitions below are
   the ABI contract that a native 32-bit port (and its clone/drop/task/file/
   process helpers) must implement before PLATFORM-03 can claim execution. */
#ifndef TEYRA_RUNTIME_LAYOUT_ABI_H
#define TEYRA_RUNTIME_LAYOUT_ABI_H

typedef __UINT16_TYPE__ teyra_u16;
typedef __UINT32_TYPE__ teyra_u32;
typedef __UINT64_TYPE__ teyra_u64;
typedef __INT32_TYPE__ teyra_i32;
typedef __SIZE_TYPE__ teyra_size;
typedef __UINTPTR_TYPE__ teyra_uintptr;
typedef void (*teyra_clone)(void *context, const void *source, void *out);
typedef void (*teyra_drop)(void *context, void *value);

#if __SIZEOF_POINTER__ == 4
/* 32-bit native profiles: pointers are four bytes, Teyra value cells and
   Result words stay eight bytes and eight-byte aligned. */
typedef struct { teyra_u32 len; teyra_u16 *data; } VStr32;
typedef struct {
    teyra_u32 len;
    teyra_u32 cap;
    teyra_u32 width;
    unsigned char *data;
    teyra_clone clone;
    teyra_drop drop;
} VArr32;
typedef struct {
    _Alignas(8) teyra_u64 tag;
    union {
        VStr32 *text;
        VArr32 *items;
        teyra_i32 integer;
        unsigned char boolean;
        double floating;
    } payload;
} VResult32;

_Static_assert(sizeof(void *) == 4, "32-bit layout requires four-byte pointers");
_Static_assert(sizeof(VStr32) == 8, "32-bit VStr is two four-byte words");
_Static_assert(__builtin_offsetof(VStr32, data) == 4, "32-bit VStr data offset changed");
_Static_assert(sizeof(VArr32) == 24, "32-bit VArr is six four-byte words");
_Static_assert(__builtin_offsetof(VArr32, data) == 12, "32-bit VArr data offset changed");
_Static_assert(__builtin_offsetof(VArr32, clone) == 16 && __builtin_offsetof(VArr32, drop) == 20,
    "32-bit VArr callback offsets changed");
_Static_assert(sizeof(VResult32) == 16, "32-bit VResult keeps a 16-byte out-parameter cell");
_Static_assert(_Alignof(VResult32) == 8, "32-bit VResult requires eight-byte alignment");
_Static_assert(__builtin_offsetof(VResult32, payload) == 8, "32-bit VResult payload must start at offset 8");
#define TEYRA_LAYOUT_PROFILE "native32"
#elif __SIZEOF_POINTER__ == 8
/* The current native runtime, expressed here so the same probe checks that
   the 32-bit contract did not drift from the shipping 64-bit one. */
typedef struct { teyra_size len; teyra_u16 *data; } VStr64;
typedef struct {
    teyra_size len;
    union { teyra_size cap; teyra_uintptr drop_next; };
    teyra_size width;
    unsigned char *data;
    teyra_clone clone;
    teyra_drop drop;
} VArr64;
typedef struct {
    teyra_u64 tag;
    union {
        VStr64 *text;
        VArr64 *items;
        teyra_i32 integer;
        unsigned char boolean;
        double floating;
    } payload;
} VResult64;

_Static_assert(sizeof(void *) == 8, "64-bit layout requires eight-byte pointers");
_Static_assert(sizeof(VStr64) == 16, "64-bit VStr is two eight-byte words");
_Static_assert(__builtin_offsetof(VStr64, data) == 8, "64-bit VStr data offset changed");
_Static_assert(sizeof(VArr64) == 48, "64-bit VArr is six eight-byte words");
_Static_assert(__builtin_offsetof(VArr64, data) == 24, "64-bit VArr data offset changed");
_Static_assert(__builtin_offsetof(VArr64, clone) == 32 && __builtin_offsetof(VArr64, drop) == 40,
    "64-bit VArr callback offsets changed");
_Static_assert(sizeof(VResult64) == 16, "64-bit VResult keeps a 16-byte out-parameter cell");
_Static_assert(_Alignof(VResult64) == 8, "64-bit VResult requires eight-byte alignment");
#define TEYRA_LAYOUT_PROFILE "native64"
#else
#error "Teyra runtime layout supports 32-bit and 64-bit pointers only"
#endif

#endif
