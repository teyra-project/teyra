#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <limits.h>
#include <errno.h>
#include <locale.h>
#include <fenv.h>
#include <stdatomic.h>
#include <time.h>
_Static_assert(sizeof(float)==4 && sizeof(double)==8 && FLT_RADIX==2 && FLT_MANT_DIG==24 && DBL_MANT_DIG==53,"Teyra requires IEEE binary32/binary64");
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
#else
#include <pthread.h>
#include <dirent.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <mach/mach_time.h>
#include <sys/event.h>
#include <sys/sysctl.h>
#else
extern char **environ;
#endif
#endif

#ifndef _WIN32
/* External libc-owned buffers must not enter the runtime allocator accounting.
   Kept even when no current file helper uses realpath(NULL), because the
   memory-check instrumentation binds that boundary before the runtime body. */
__attribute__((unused)) static void vr_free_external(void *allocation) { free(allocation); }
#endif

typedef struct { size_t len; uint16_t *data; } VStr;
/* The payload owns the immutable UTF-16 contents and an atomic shared count.
   String hashing and equality are Teyra code in std/hash; the runtime keeps
   no cached fingerprint or second key state. */
typedef struct { _Atomic size_t references; } VStrPayload;
/* compiler/llvm/data.te emits this exact count for program-lifetime
   literals. Sharing immutable literals must not dirty the payload page. */
#define VR_LITERAL_REFERENCES (UINT64_C(1) << 62)
typedef void (*VClone)(void *, const void *, void *);
typedef void (*VDrop)(void *, void *);
/* Null clone and drop callbacks mark elements copied bitwise without cleanup. */
typedef struct { size_t len; union { size_t cap; uintptr_t drop_next; }; size_t width; unsigned char *data; VClone clone; VDrop drop; } VArr;
_Noreturn void vr_fail(int32_t code);
enum { VR_INLINE_ARRAY_LIMIT = 128, VR_ARRAY_FLOOR = 16, VR_SMALL_BUFFER = 32 };
static size_t array_inline_offset(void) {
    size_t size=sizeof(VArr),alignment=_Alignof(max_align_t),remainder=size%alignment;
    if(remainder && alignment-remainder>SIZE_MAX-size)vr_fail(4);
    return size+(remainder?alignment-remainder:0);
}
static unsigned char *array_inline_data(VArr *a) {
    return (unsigned char *)a+array_inline_offset();
}
static int array_is_inline(const VArr *a) {
    return a && a->data==(const unsigned char *)a+array_inline_offset();
}
/* The six-word public header is unchanged. When a hosted array leaves
   inline storage, the unused inline slot records how many cells precede
   data. cap is the contiguous capacity at data, including live cells.
   The drop queue can reuse cap without losing the allocation's base. */
static size_t array_front(const VArr *a) {
    if (array_is_inline(a)) return 0;
    size_t cells;
    memcpy(&cells, (const unsigned char *)a + array_inline_offset(), sizeof(cells));
    return cells;
}
static void array_set_front(VArr *a, size_t cells) {
    memcpy(array_inline_data(a), &cells, sizeof(cells));
}
/* Moving the beginning or queuing a drop can change both cap and len.
   Keep the allocation size separately, in the unused inline tail. */
static size_t array_block_size(const VArr *a) {
    size_t bytes;
    memcpy(&bytes, (const unsigned char *)a + array_inline_offset() + sizeof(size_t), sizeof(bytes));
    return bytes;
}
static void array_set_block_size(VArr *a, size_t bytes) {
    memcpy(array_inline_data(a) + sizeof(size_t), &bytes, sizeof(bytes));
}
_Static_assert(VR_ARRAY_FLOOR >= 2 * sizeof(size_t), "array window storage");

/* Keep a bounded cache on threads where teardown drains it. Instrumented
   builds count malloc and free per test and must see every release. */
#if !defined(TEYRA_DEV_MODULE) && !defined(TEYRA_TRACK_ALLOCATIONS)
enum { ARRAY_CACHE_LIMIT = 64 };
typedef struct {
    VArr *slots[2][ARRAY_CACHE_LIMIT];
    unsigned char *buffers[ARRAY_CACHE_LIMIT];
    unsigned count[2], reserved, limit;
} ArrayCache;
static _Thread_local ArrayCache arrays;
void vr_array_cache_enter(void) {
    arrays.limit = ARRAY_CACHE_LIMIT;
}
static VArr *take_array(size_t bytes) {
    const unsigned bin = bytes > VR_ARRAY_FLOOR;
    if(bytes > VR_SMALL_BUFFER || !arrays.count[bin])return NULL;
    return arrays.slots[bin][--arrays.count[bin]];
}
static int keep_array(VArr *a,size_t bytes) {
    const unsigned bin = bytes > VR_ARRAY_FLOOR;
    if(bytes > VR_SMALL_BUFFER || arrays.count[bin] == arrays.limit)return 0;
    arrays.slots[bin][arrays.count[bin]++]=a;
    return 1;
}
static unsigned char *take_buffer(size_t bytes) {
    if(bytes != VR_SMALL_BUFFER || !arrays.reserved)return NULL;
    return arrays.buffers[--arrays.reserved];
}
static int keep_buffer(unsigned char *data, size_t bytes) {
    if(bytes != VR_SMALL_BUFFER || arrays.reserved == arrays.limit)return 0;
    arrays.buffers[arrays.reserved++]=data;
    return 1;
}
static void finish_array_cache(void) {
    arrays.limit=0;
    for(unsigned bin = 0; bin < 2; ++bin)
        while(arrays.count[bin])free(arrays.slots[bin][--arrays.count[bin]]);
    while(arrays.reserved)free(arrays.buffers[--arrays.reserved]);
}
#else
void vr_array_cache_enter(void) {}
static VArr *take_array(size_t bytes) { (void)bytes; return NULL; }
static int keep_array(VArr *a,size_t bytes) { (void)a; (void)bytes; return 0; }
static unsigned char *take_buffer(size_t bytes) { (void)bytes; return NULL; }
static int keep_buffer(unsigned char *data, size_t bytes) { (void)data; (void)bytes; return 0; }
static void finish_array_cache(void) {}
#endif

static void array_release_data(VArr *a) {
    if (a->data && !array_is_inline(a)) {
        unsigned char *base = a->data - array_front(a) * a->width;
        if (!keep_buffer(base, array_block_size(a))) free(base);
    }
}
static void array_release(VArr *a) {
    if(!a)return;
    const size_t bytes=array_is_inline(a)?a->len*a->width:0;
    array_release_data(a);
    if(!keep_array(a,bytes))free(a);
}
typedef struct {
    int32_t (*get)(const uint16_t *, size_t, int32_t);
    void (*set)(const uint16_t *, size_t, int32_t);
} VHost;
static const VHost *host;
void vr_set_host(const VHost *api) { host = api; }
/* x86 CPUID and XGETBV probe used by std/hardware. The result is ten native
   u64 cells so the Teyra side never depends on a C aggregate layout:
     0 max basic leaf, 1..4 leaf 1 EAX/EBX/ECX/EDX,
     5..8 leaf 7 subleaf 0 EAX/EBX/ECX/EDX, 9 XCR0.
   XCR0 is written only when leaf 1 advertises both XSAVE and OSXSAVE, so
   XGETBV is never executed when the OS has not enabled the instruction. */
void vr_cpu_x86_probe(uint64_t address) {
    uint64_t *out = (uint64_t *)(uintptr_t)address;
    if (!out) { return; }
    for (int index = 0; index < 10; index += 1) { out[index] = 0; }
#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
    uint32_t eax = 0; uint32_t ebx = 0; uint32_t ecx = 0; uint32_t edx = 0;
    __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    const uint32_t maxBasic = eax;
    out[0] = (uint64_t)maxBasic;
    if (maxBasic >= 1u) {
        eax = 1u; ebx = 0u; ecx = 0u; edx = 0u;
        __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
        out[1] = (uint64_t)eax; out[2] = (uint64_t)ebx; out[3] = (uint64_t)ecx; out[4] = (uint64_t)edx;
        if ((ecx & (1u << 26)) != 0u && (ecx & (1u << 27)) != 0u) {
            uint32_t low = 0; uint32_t high = 0;
            __asm__ volatile ("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
            out[9] = ((uint64_t)high << 32) | (uint64_t)low;
        }
    }
    if (maxBasic >= 7u) {
        eax = 7u; ebx = 0u; ecx = 0u; edx = 0u;
        __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
        out[5] = (uint64_t)eax; out[6] = (uint64_t)ebx; out[7] = (uint64_t)ecx; out[8] = (uint64_t)edx;
    }
#endif
}

/* Hardware feature mask shared with std/hardware. The bit layout is the
   CpuFeatures mask documented by std/hardware; the compiler's @dispatch
   resolver and the Teyra detector must therefore observe identical bits.
   This slice implements Apple arm64 detection only; every other host reports
   baseline (zero), which safely selects the fallback variant. */
#define VR_FEAT_SHA1    (UINT64_C(1) << 0)
#define VR_FEAT_SHA256  (UINT64_C(1) << 1)
#define VR_FEAT_SHA512  (UINT64_C(1) << 2)
#define VR_FEAT_SHA3    (UINT64_C(1) << 3)
#define VR_FEAT_AES     (UINT64_C(1) << 4)
#define VR_FEAT_PMULL   (UINT64_C(1) << 5)
#define VR_FEAT_CRC32   (UINT64_C(1) << 6)
#define VR_FEAT_DOTPROD (UINT64_C(1) << 7)
#define VR_FEAT_I8MM    (UINT64_C(1) << 8)
#define VR_FEAT_LSE     (UINT64_C(1) << 9)
#define VR_FEAT_FP16    (UINT64_C(1) << 10)
#define VR_FEAT_SVE     (UINT64_C(1) << 11)
#define VR_FEAT_SVE2    (UINT64_C(1) << 12)
#define VR_FEAT_NEON    (UINT64_C(1) << 13)

/* Native imports resolve symbols through dlsym, so these runtime entry points
   must survive Mach-O/ELF section garbage collection even when no Teyra
   function calls them directly. */
__attribute__((used)) uint64_t vr_cpu_feature_mask_raw(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    static uint64_t cached;
    static int ready;
    if (!ready) {
        uint64_t bits = 0;
        const char *keys[] = {
            "hw.optional.arm.FEAT_SHA1", "hw.optional.arm.FEAT_SHA256", "hw.optional.arm.FEAT_SHA512",
            "hw.optional.arm.FEAT_SHA3", "hw.optional.arm.FEAT_AES", "hw.optional.arm.FEAT_PMULL",
            "hw.optional.arm.FEAT_CRC32", "hw.optional.arm.FEAT_DotProd", "hw.optional.arm.FEAT_I8MM",
            "hw.optional.arm.FEAT_LSE", "hw.optional.arm.FEAT_FP16", "hw.optional.arm.FEAT_SVE",
            "hw.optional.arm.FEAT_SVE2", "hw.optional.arm.AdvSIMD"
        };
        const uint64_t masks[] = { VR_FEAT_SHA1, VR_FEAT_SHA256, VR_FEAT_SHA512, VR_FEAT_SHA3,
            VR_FEAT_AES, VR_FEAT_PMULL, VR_FEAT_CRC32, VR_FEAT_DOTPROD, VR_FEAT_I8MM,
            VR_FEAT_LSE, VR_FEAT_FP16, VR_FEAT_SVE, VR_FEAT_SVE2, VR_FEAT_NEON };
        for (size_t index = 0; index < sizeof(keys) / sizeof(keys[0]); index += 1) {
            int value = 0; size_t size = sizeof(value);
            if (sysctlbyname(keys[index], &value, &size, NULL, 0) == 0 && size == sizeof(value) && value != 0) {
                bits |= masks[index];
            }
        }
        cached = bits; ready = 1;
    }
    return cached;
#else
    return UINT64_C(0);
#endif
}

static int vr_ascii_lower(int value) {
    if (value >= 'A' && value <= 'Z') { return value + ('a' - 'A'); }
    return value;
}
static int vr_feature_name(const char *text, size_t start, size_t end, const char *wanted) {
    const size_t length = end - start;
    if (strlen(wanted) != length) { return 0; }
    for (size_t index = 0; index < length; index += 1) {
        if (vr_ascii_lower((unsigned char)text[start + index]) != vr_ascii_lower((unsigned char)wanted[index])) { return 0; }
    }
    return 1;
}
static uint64_t vr_override_mask(const char *text, size_t start, size_t end) {
    if (vr_feature_name(text, start, end, "sha1")) { return VR_FEAT_SHA1; }
    if (vr_feature_name(text, start, end, "sha2")) { return VR_FEAT_SHA256 | VR_FEAT_SHA512; }
    if (vr_feature_name(text, start, end, "sha256")) { return VR_FEAT_SHA256; }
    if (vr_feature_name(text, start, end, "sha512")) { return VR_FEAT_SHA512; }
    if (vr_feature_name(text, start, end, "sha3")) { return VR_FEAT_SHA3; }
    if (vr_feature_name(text, start, end, "aes")) { return VR_FEAT_AES; }
    if (vr_feature_name(text, start, end, "pmull")) { return VR_FEAT_PMULL; }
    if (vr_feature_name(text, start, end, "crc32") || vr_feature_name(text, start, end, "crc") ||
        vr_feature_name(text, start, end, "crc32c")) { return VR_FEAT_CRC32; }
    if (vr_feature_name(text, start, end, "dotprod")) { return VR_FEAT_DOTPROD; }
    if (vr_feature_name(text, start, end, "i8mm")) { return VR_FEAT_I8MM; }
    if (vr_feature_name(text, start, end, "lse")) { return VR_FEAT_LSE; }
    if (vr_feature_name(text, start, end, "fp16")) { return VR_FEAT_FP16; }
    if (vr_feature_name(text, start, end, "sve")) { return VR_FEAT_SVE; }
    if (vr_feature_name(text, start, end, "sve2")) { return VR_FEAT_SVE2; }
    if (vr_feature_name(text, start, end, "neon") || vr_feature_name(text, start, end, "asimd")) { return VR_FEAT_NEON; }
    return UINT64_C(0);
}
static void vr_apply_feature_list(const char *text, int enable, uint64_t *bits) {
    if (!text || !bits) { return; }
    size_t at = 0;
    while (text[at] != 0) {
        while (text[at] == ',' || text[at] == ' ' || text[at] == '\t' || text[at] == '\n' || text[at] == '\r') { at += 1; }
        if (text[at] == 0) { return; }
        const size_t start = at;
        while (text[at] != 0 && text[at] != ',') { at += 1; }
        size_t end = at;
        while (end > start) {
            const char trailing = text[end - 1];
            if (trailing != ' ' && trailing != '\t' && trailing != '\n' && trailing != '\r') { break; }
            end -= 1;
        }
        if (end - start <= 32) {
            const uint64_t mask = vr_override_mask(text, start, end);
            if (mask != UINT64_C(0)) {
                if (enable) { *bits |= mask; } else { *bits &= ~mask; }
            }
        }
    }
}
/* Overrides are applied once, force first and disable second, matching
   std/hardware: a name in both lists is disabled. */
__attribute__((used)) uint64_t vr_cpu_feature_mask(void) {
    static uint64_t cached;
    static int ready;
    if (!ready) {
        uint64_t bits = vr_cpu_feature_mask_raw();
        vr_apply_feature_list(getenv("TEYRA_FORCE_FEATURES"), 1, &bits);
        vr_apply_feature_list(getenv("TEYRA_DISABLE_FEATURES"), 0, &bits);
        cached = bits; ready = 1;
    }
    return cached;
}

/* ARMv8 CRC32C (Castagnoli) primitive used by an @target("crc32") variant.
   The function is called only after the resolver observes CRC32 support, so
   the instruction is never executed on a baseline-only host.
   The function-level target attribute is required for device iOS builds:
   clang otherwise assembles this body for the baseline apple-ios triple,
   where crc32cx/crc32cb are rejected even though the runtime resolver gates
   the call. Baseline call sites stay in baseline-compiled functions. */
#if defined(__APPLE__) && defined(__aarch64__)
#define VR_CRC32C_TARGET __attribute__((target("+crc")))
#else
#define VR_CRC32C_TARGET
#endif
__attribute__((used)) VR_CRC32C_TARGET uint32_t vr_crc32c_hw(uint32_t crc, const uint8_t *data, size_t length) {
#if defined(__APPLE__) && defined(__aarch64__)
    while (length >= 8) {
        uint64_t word = 0;
        memcpy(&word, data, sizeof(word));
        uint32_t next = 0;
        __asm__ volatile ("crc32cx %w0, %w1, %x2" : "=r"(next) : "r"(crc), "r"(word));
        crc = next; data += 8; length -= 8;
    }
    while (length > 0) {
        uint32_t next = 0;
        __asm__ volatile ("crc32cb %w0, %w1, %w2" : "=r"(next) : "r"(crc), "r"((uint32_t)*data));
        crc = next; data += 1; length -= 1;
    }
    return crc;
#else
    (void)crc; (void)data; (void)length;
    return UINT32_C(0);
#endif
}

_Noreturn void vr_fail(int32_t code) {
    const char *message = "panic";
    switch (code) {
        case 1: message = "integer overflow"; break;
        case 2: message = "division by zero"; break;
        case 3: message = "index out of bounds"; break;
        case 4: message = "allocation failed or size overflow"; break;
        case 5: message = "float cannot be represented as int"; break;
        case 6: message = "string index assignment requires one UTF-16 code unit"; break;
        case 7: message = "invalid function value"; break;
        case 8: message = "invalid ownership work context"; break;
        case 9: message = "numeric conversion out of range"; break;
        case 10: message = "shift count out of range"; break;
        case 11: message = "conflicting shared payload access"; break;
        case 12: message = "invalid shared ownership state"; break;
        case 13: message = "system random source unavailable"; break;
        case 14: message = "invalid context frame or payload type"; break;
        case 15: message = "invalid native task state"; break;
        case 16: message = "executor stalled: no ready tasks or event sources"; break;
        case 17: message = "system clock unavailable or time conversion overflow"; break;
        case 18: message = "cannot restore execution context inside synchronous context"; break;
        case 19: message = "invalid native dispatch state"; break;
        case 20: message = "invalid atomic order or width"; break;
        case 21: message = "thread stack limit reached"; break;
    }
    fprintf(stderr, "Teyra runtime error: %s\n", message);
    fflush(NULL);
    exit(70);
}
/* Check the actual thread on every entry that can extend the call chain.
   Stack discovery can allocate on glibc, so keep it out of the hot path.
   Re-discover on a switch to an unrelated stack on the same thread. */
typedef struct { uintptr_t low, high, stop; } VrStackBounds;
static _Thread_local VrStackBounds vr_stack_bounds;

#if defined(__APPLE__)
/* Darwin resolves a thread-local address via a function call. Only the
   process-lifetime main stack can be cached by address alone: a worker's
   mapping may be reused with different bounds after pthread_exit. */
static _Atomic(uintptr_t) vr_main_stack_stop = UINTPTR_MAX;
static _Atomic(uintptr_t) vr_main_stack_high;
#endif

static __attribute__((noinline)) void vr_stack_discover(uintptr_t sp) {
    uintptr_t low = 0, high = 0;
#if defined(__APPLE__)
    pthread_t thread = pthread_self();
    high = (uintptr_t)pthread_get_stackaddr_np(thread);
    size_t size = pthread_get_stacksize_np(thread);
    if (high >= size) low = high - size;
#elif defined(_WIN32)
    MEMORY_BASIC_INFORMATION region;
    if (VirtualQuery((void *)sp, &region, sizeof(region))) {
        low = (uintptr_t)region.AllocationBase;
        high = (uintptr_t)region.BaseAddress + region.RegionSize;
    }
#elif defined(__linux__) || defined(__ANDROID__)
    pthread_attr_t attr;
    if (!pthread_getattr_np(pthread_self(), &attr)) {
        void *base = NULL;
        size_t bytes = 0;
        if (!pthread_attr_getstack(&attr, &base, &bytes)) {
            low = (uintptr_t)base;
            high = low + bytes;
        }
        pthread_attr_destroy(&attr);
    }
#endif
    const int known = low && sp >= low && sp < high;
    if (!known) {
        /* No OS bounds available. Limit additional descent from this entry. */
        high = sp + 4096;
        low = sp > 512 * 1024 ? sp - 512 * 1024 : 0;
    }
    uintptr_t reserve = 272 * 1024;
    if (reserve > (high - low) * 3 / 4) reserve = (high - low) * 3 / 4;
    vr_stack_bounds = (VrStackBounds){low, high, low + reserve};
#if defined(__APPLE__)
    if (known && pthread_main_np()) {
        /* Either initial value makes the fast check fail closed. Workers
           and alternate stacks always use their own thread-local bounds. */
        atomic_store_explicit(&vr_main_stack_stop, low + reserve, memory_order_relaxed);
        atomic_store_explicit(&vr_main_stack_high, high, memory_order_relaxed);
    }
#endif
}

#if defined(__APPLE__)
__attribute__((noinline))
#endif
static void vr_stack_check_thread(uintptr_t sp) {
    if (sp < vr_stack_bounds.low || sp >= vr_stack_bounds.high) vr_stack_discover(sp);
    if (sp < vr_stack_bounds.stop) vr_fail(21);
}

void vr_stack_check(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    uintptr_t sp;
    __asm__ volatile ("mov %0, sp" : "=r"(sp));
#else
    unsigned char marker;
    const uintptr_t sp = (uintptr_t)&marker;
#endif
#if defined(__APPLE__)
    const uintptr_t stop = atomic_load_explicit(&vr_main_stack_stop, memory_order_relaxed);
    const uintptr_t high = atomic_load_explicit(&vr_main_stack_high, memory_order_relaxed);
#if defined(__aarch64__) && defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && defined(__OPTIMIZE__) && !defined(TEYRA_DEV_MODULE)
    /* On macOS arm64 let the common main-stack case fall through to ret. */
    if (__builtin_expect(sp >= stop && sp < high, 1)) return;
#else
    if (sp >= stop && sp < high) return;
#endif
#endif
    vr_stack_check_thread(sp);
}

/* Hosted atomics use the C11 builtins with a dynamic order argument. The
   Teyra surface validates the order enum first; these checks keep a corrupted
   or forged code from reaching an undefined C11 memory order. */
static int vr_atomic_load_order(uint64_t order) {
    switch (order) {
        case 0: return __ATOMIC_RELAXED;
        case 1: return __ATOMIC_ACQUIRE;
        case 2: return __ATOMIC_SEQ_CST;
        default: vr_fail(20);
    }
}
static int vr_atomic_store_order(uint64_t order) {
    switch (order) {
        case 0: return __ATOMIC_RELAXED;
        case 1: return __ATOMIC_RELEASE;
        case 2: return __ATOMIC_SEQ_CST;
        default: vr_fail(20);
    }
}
static int vr_atomic_rmw_order(uint64_t order) {
    switch (order) {
        case 0: return __ATOMIC_RELAXED;
        case 1: return __ATOMIC_ACQUIRE;
        case 2: return __ATOMIC_SEQ_CST;
        case 3: return __ATOMIC_RELEASE;
        case 4: return __ATOMIC_ACQ_REL;
        default: vr_fail(20);
    }
}
static int vr_atomic_fence_order(uint64_t order) {
    switch (order) {
        case 0: return __ATOMIC_ACQUIRE;
        case 1: return __ATOMIC_RELEASE;
        case 2: return __ATOMIC_ACQ_REL;
        case 3: return __ATOMIC_SEQ_CST;
        default: vr_fail(20);
    }
}
static int vr_atomic_cas_order(uint64_t success, uint64_t failure) {
    const int success_order = vr_atomic_rmw_order(success);
    if (failure != 0 && failure != 1 && failure != 2) vr_fail(20);
    switch (success) {
        case 0: if (failure != 0) vr_fail(20); break;
        case 1: if (failure > 1) vr_fail(20); break;
        case 3: if (failure != 0) vr_fail(20); break;
        case 4: if (failure > 1) vr_fail(20); break;
        case 2: break;
        default: vr_fail(20);
    }
    return success_order;
}
static int vr_atomic_cas_failure_order(uint64_t failure) {
    return vr_atomic_load_order(failure);
}
static void vr_atomic_load_width(void *out, void *cell, uint64_t size, int order) {
    switch (size) {
        case 1: *(uint8_t *)out = __atomic_load_n((uint8_t *)cell, order); return;
        case 2: *(uint16_t *)out = __atomic_load_n((uint16_t *)cell, order); return;
        case 4: *(uint32_t *)out = __atomic_load_n((uint32_t *)cell, order); return;
        case 8: *(uint64_t *)out = __atomic_load_n((uint64_t *)cell, order); return;
        default: vr_fail(20);
    }
}
static void vr_atomic_store_width(void *cell, const void *value, uint64_t size, int order) {
    switch (size) {
        case 1: __atomic_store_n((uint8_t *)cell, *(const uint8_t *)value, order); return;
        case 2: __atomic_store_n((uint16_t *)cell, *(const uint16_t *)value, order); return;
        case 4: __atomic_store_n((uint32_t *)cell, *(const uint32_t *)value, order); return;
        case 8: __atomic_store_n((uint64_t *)cell, *(const uint64_t *)value, order); return;
        default: vr_fail(20);
    }
}
static void vr_atomic_swap_width(void *out, void *cell, const void *value, uint64_t size, int order) {
    switch (size) {
        case 1: *(uint8_t *)out = __atomic_exchange_n((uint8_t *)cell, *(const uint8_t *)value, order); return;
        case 2: *(uint16_t *)out = __atomic_exchange_n((uint16_t *)cell, *(const uint16_t *)value, order); return;
        case 4: *(uint32_t *)out = __atomic_exchange_n((uint32_t *)cell, *(const uint32_t *)value, order); return;
        case 8: *(uint64_t *)out = __atomic_exchange_n((uint64_t *)cell, *(const uint64_t *)value, order); return;
        default: vr_fail(20);
    }
}
static void vr_atomic_add_width(void *out, void *cell, const void *value, uint64_t size, int order) {
    switch (size) {
        case 1: *(uint8_t *)out = __atomic_fetch_add((uint8_t *)cell, *(const uint8_t *)value, order); return;
        case 2: *(uint16_t *)out = __atomic_fetch_add((uint16_t *)cell, *(const uint16_t *)value, order); return;
        case 4: *(uint32_t *)out = __atomic_fetch_add((uint32_t *)cell, *(const uint32_t *)value, order); return;
        case 8: *(uint64_t *)out = __atomic_fetch_add((uint64_t *)cell, *(const uint64_t *)value, order); return;
        default: vr_fail(20);
    }
}
static void vr_atomic_sub_width(void *out, void *cell, const void *value, uint64_t size, int order) {
    switch (size) {
        case 1: *(uint8_t *)out = __atomic_fetch_sub((uint8_t *)cell, *(const uint8_t *)value, order); return;
        case 2: *(uint16_t *)out = __atomic_fetch_sub((uint16_t *)cell, *(const uint16_t *)value, order); return;
        case 4: *(uint32_t *)out = __atomic_fetch_sub((uint32_t *)cell, *(const uint32_t *)value, order); return;
        case 8: *(uint64_t *)out = __atomic_fetch_sub((uint64_t *)cell, *(const uint64_t *)value, order); return;
        default: vr_fail(20);
    }
}
static void vr_atomic_cas_width(void *out, void *cell, const void *expected, const void *value,
    uint64_t size, int success, int failure) {
    switch (size) {
        case 1: {
            uint8_t current = *(const uint8_t *)expected;
            __atomic_compare_exchange_n((uint8_t *)cell, &current, *(const uint8_t *)value, 0, success, failure);
            *(uint8_t *)out = current; return;
        }
        case 2: {
            uint16_t current = *(const uint16_t *)expected;
            __atomic_compare_exchange_n((uint16_t *)cell, &current, *(const uint16_t *)value, 0, success, failure);
            *(uint16_t *)out = current; return;
        }
        case 4: {
            uint32_t current = *(const uint32_t *)expected;
            __atomic_compare_exchange_n((uint32_t *)cell, &current, *(const uint32_t *)value, 0, success, failure);
            *(uint32_t *)out = current; return;
        }
        case 8: {
            uint64_t current = *(const uint64_t *)expected;
            __atomic_compare_exchange_n((uint64_t *)cell, &current, *(const uint64_t *)value, 0, success, failure);
            *(uint64_t *)out = current; return;
        }
        default: vr_fail(20);
    }
}
void vr_atomic_load_ordered(void *out, uint64_t cell, uint64_t size, uint64_t order) {
    vr_atomic_load_width(out, (void *)(uintptr_t)cell, size, vr_atomic_load_order(order));
}
void vr_atomic_store_ordered(uint64_t cell, const void *value, uint64_t size, uint64_t order) {
    vr_atomic_store_width((void *)(uintptr_t)cell, value, size, vr_atomic_store_order(order));
}
void vr_atomic_swap_ordered(void *out, uint64_t cell, const void *value, uint64_t size, uint64_t order) {
    vr_atomic_swap_width(out, (void *)(uintptr_t)cell, value, size, vr_atomic_rmw_order(order));
}
void vr_atomic_add_ordered(void *out, uint64_t cell, const void *value, uint64_t size, uint64_t order) {
    vr_atomic_add_width(out, (void *)(uintptr_t)cell, value, size, vr_atomic_rmw_order(order));
}
void vr_atomic_sub_ordered(void *out, uint64_t cell, const void *value, uint64_t size, uint64_t order) {
    vr_atomic_sub_width(out, (void *)(uintptr_t)cell, value, size, vr_atomic_rmw_order(order));
}
void vr_atomic_cas_ordered(void *out, uint64_t cell, const void *expected, const void *value,
    uint64_t size, uint64_t success, uint64_t failure) {
    vr_atomic_cas_width(out, (void *)(uintptr_t)cell, expected, value, size,
        vr_atomic_cas_order(success, failure), vr_atomic_cas_failure_order(failure));
}
void vr_atomic_fence_ordered(uint64_t order) {
    __atomic_thread_fence(vr_atomic_fence_order(order));
}


static void *allocate(size_t n, size_t width) {
    if (width && n > SIZE_MAX / width) vr_fail(4);
    void *p = malloc(n ? n * width : 1);
    if (!p) vr_fail(4);
    return p;
}
static VStrPayload *str_payload(const uint16_t *data) {
    return (VStrPayload *)((unsigned char *)data-sizeof(VStrPayload));
}
/* Large payloads reserve four aligned words after the last UTF-16 unit.
   A word proves the absence of one unit in an interval. It never stores
   a string, a pointer, or a positive search result. Readers can use any
   complete snapshot, even if another reader has since evicted the entry.
   Literal payloads have no writable extension. */
enum { STR_RANGE_MIN = 8192, STR_RANGE_SLOTS = 4, STR_RANGE_STEP = 256 };
typedef struct { _Atomic uint64_t slots[STR_RANGE_SLOTS]; } StrRanges;
static StrRanges *str_ranges(uint16_t *data,size_t length) {
    uintptr_t end=(uintptr_t)(data+length);
    size_t padding=(size_t)(-end)&(_Alignof(StrRanges)-1);
    return (StrRanges *)((unsigned char *)(data+length)+padding);
}
static void str_ranges_reset(uint16_t *data,size_t length) {
    if(length<STR_RANGE_MIN)return;
    StrRanges *ranges=str_ranges(data,length);
    for(unsigned i=0;i<STR_RANGE_SLOTS;i++)atomic_init(&ranges->slots[i],0);
}
static uint16_t *str_payload_new(size_t length) {
    size_t units=length?length:1;
    size_t extra=length<STR_RANGE_MIN?0:sizeof(StrRanges)+_Alignof(StrRanges)-1;
    if(units>(SIZE_MAX-sizeof(VStrPayload)-extra)/sizeof(uint16_t))vr_fail(4);
    VStrPayload *payload=allocate(1,sizeof(VStrPayload)+units*sizeof(uint16_t)+extra);
    atomic_init(&payload->references,1);
    uint16_t *data=(uint16_t *)(payload+1);
    str_ranges_reset(data,length);
    return data;
}
static int str_payload_try_retain(const uint16_t *data) {
    VStrPayload *payload=str_payload(data);
    size_t references=atomic_load_explicit(&payload->references,memory_order_relaxed);
    for(;;) {
        if(!references)vr_fail(12);
        if(references==VR_LITERAL_REFERENCES)return 1;
        if(references==VR_LITERAL_REFERENCES-1 || references==SIZE_MAX)return 0;
        if(atomic_compare_exchange_weak_explicit(&payload->references,&references,references+1,
                memory_order_relaxed,memory_order_relaxed))return 1;
    }
}
static void str_payload_release(const uint16_t *data) {
    VStrPayload *payload=str_payload(data);
    if(atomic_load_explicit(&payload->references,memory_order_relaxed)==VR_LITERAL_REFERENCES)return;
    size_t references=atomic_fetch_sub_explicit(&payload->references,1,memory_order_acq_rel);
    if(!references)vr_fail(12);
    if(references==1)free(payload);
}
static void str_ensure_unique(VStr *value) {
    VStrPayload *payload=str_payload(value->data);
    if(atomic_load_explicit(&payload->references,memory_order_acquire)==1) {
        str_ranges_reset(value->data,value->len);
        return;
    }
    uint16_t *copy=str_payload_new(value->len);
    if(value->len)memcpy(copy,value->data,value->len*sizeof(uint16_t));
    str_payload_release(value->data);
    value->data=copy;
}
/* This prefilter can leave up to one vector block for the regular
   ordered candidate scan, which checks both ends and the full pattern.
   memcpy keeps every SIMD load valid for a two-byte aligned source. */
static inline int str_probe_block(const uint16_t *src,uint16_t unit) {
#if defined(__clang__) || defined(__GNUC__)
    typedef uint16_t Units __attribute__((vector_size(16)));
    Units found={0};
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
    for(unsigned i=0;i<STR_RANGE_STEP;i+=8) {
        Units v;
        memcpy(&v,src+i,sizeof(v));
        found|=(Units)(v==unit);
    }
    uint64_t halves[2];
    memcpy(halves,&found,sizeof(found));
    return (halves[0]|halves[1])!=0;
#else
    for(unsigned i=0;i<STR_RANGE_STEP;i++)if(src[i]==unit)return 1;
    return 0;
#endif
}
static size_t str_probe_units(const VStr *s,StrRanges *ranges,size_t from,size_t count,
                              uint16_t unit,int reverse) {
    const size_t end=from+count;
    const unsigned slot=(unit^(unit>>6))&(STR_RANGE_SLOTS-1);
    size_t rest=count;
    if(ranges) {
        const uint64_t span=atomic_load_explicit(&ranges->slots[slot],memory_order_relaxed);
        if((uint16_t)(span>>48)==unit) {
            const size_t left=(uint32_t)span;
            const size_t right=left+(size_t)(uint16_t)(span>>32)*STR_RANGE_STEP;
            if(reverse && left<end && end<=right)rest=left>from?left-from:0;
            if(!reverse && left<=from && from<right)rest=right<end?end-right:0;
        }
    }
    const size_t initial=rest;
    while(rest>=STR_RANGE_STEP) {
        const uint16_t *base=s->data+(reverse?from+rest-STR_RANGE_STEP:end-rest);
        if(str_probe_block(base,unit))break;
        /* Overlap part of the first empty block to align later loads.
           Never advance past the region we actually inspected. */
        size_t offset=((uintptr_t)base/sizeof(*base))&31;
        size_t overlap=reverse?((-offset)&31):offset;
        rest-=STR_RANGE_STEP-overlap;
    }
    if(ranges && initial-rest>=STR_RANGE_MIN/2) {
        size_t blocks=(count-rest)/STR_RANGE_STEP;
        if(blocks>UINT16_MAX)blocks=UINT16_MAX;
        const size_t left=reverse?end-blocks*STR_RANGE_STEP:from;
        const uint64_t span=((uint64_t)unit<<48)|((uint64_t)blocks<<32)|left;
        atomic_store_explicit(&ranges->slots[slot],span,memory_order_relaxed);
    }
    return rest;
}
uint64_t vr_text_skip_empty(const VStr *text,const VStr *pattern,uint64_t start,uint64_t count,int32_t reverse) {
    if(!pattern->len || text->len>INT32_MAX || start>text->len || count>text->len-start ||
       pattern->len-1>text->len-start-count)vr_fail(3);
    if(count<STR_RANGE_MIN)return count;
    const VStrPayload *payload=str_payload(text->data);
    StrRanges *ranges=atomic_load_explicit(&payload->references,memory_order_relaxed)==VR_LITERAL_REFERENCES
        ? NULL : str_ranges(text->data,text->len);
    size_t rest=str_probe_units(text,ranges,start,count,pattern->data[0],reverse);
    if(rest>=STR_RANGE_MIN && pattern->len>1) {
        size_t tail=pattern->len-1;
        size_t from=start+(reverse?0:count-rest);
        rest=str_probe_units(text,ranges,from+tail,rest,pattern->data[tail],reverse);
    }
    return rest;
}
/* String copies reuse header blocks from a bounded per-thread list; the
   runtime end releases it. Dev modules stay synchronous and avoid native TLS,
   as for the context head below. */
#ifdef TEYRA_DEV_MODULE
#define VR_STRING_LOCAL
#else
#define VR_STRING_LOCAL _Thread_local
#endif
#define STRING_HEADER_CACHE 64
typedef struct {
    VStr *slots[STRING_HEADER_CACHE];
    unsigned count;
} StringHeaderCache;
static VR_STRING_LOCAL StringHeaderCache string_headers;
static VStr *string_header_new(void) {
    StringHeaderCache *cache = &string_headers;
    if(cache->count)return cache->slots[--cache->count];
    return allocate(1,sizeof(VStr));
}
static void string_header_release(VStr *header) {
    StringHeaderCache *cache = &string_headers;
    if(cache->count < STRING_HEADER_CACHE) {
        cache->slots[cache->count++] = header;
        return;
    }
    free(header);
}
static void string_header_finish(void) {
    StringHeaderCache *cache = &string_headers;
    while(cache->count)free(cache->slots[--cache->count]);
}
static VStr *str_new_with_length(size_t length) {
    VStr *value=string_header_new();
    value->len=length;value->data=str_payload_new(length);
    return value;
}
void *vr_temp_alloc(uint64_t bytes) {
    if (bytes > SIZE_MAX) vr_fail(4);
    return allocate(1, (size_t)bytes);
}
void vr_temp_free(void *data) { free(data); }
void *vr_coro_alloc(size_t size){return allocate(1,size);}
void vr_coro_free(void *data){free(data);}
/* Exact scaled clocks without target-specific C __int128. */
uint64_t vr_time_scale(uint64_t value,uint64_t numerator,uint64_t denominator) {
    if(!denominator)vr_fail(17);
    uint64_t a0=(uint32_t)value,a1=value>>32,b0=(uint32_t)numerator,b1=numerator>>32;
    uint64_t p0=a0*b0,p1=a0*b1,p2=a1*b0,p3=a1*b1;
    uint64_t middle=(p0>>32)+(uint32_t)p1+(uint32_t)p2;
    uint64_t low=(middle<<32)|(uint32_t)p0,high=p3+(p1>>32)+(p2>>32)+(middle>>32);
    if(high>=denominator)vr_fail(17);
    uint64_t quotient=0,remainder=high;
    for(unsigned bit=64;bit>0;){
        bit--;int overflow=(int)(remainder>>63);remainder=(remainder<<1)|((low>>bit)&1);
        if(overflow || remainder>=denominator){remainder-=denominator;quotient|=UINT64_C(1)<<bit;}
    }
    return quotient;
}
uint64_t vr_time_monotonic(void) {
#ifdef _WIN32
    static _Atomic uint64_t frequency;
    uint64_t scale=atomic_load_explicit(&frequency,memory_order_relaxed);
    if(!scale){LARGE_INTEGER found;if(!QueryPerformanceFrequency(&found) || found.QuadPart<=0)vr_fail(17);scale=(uint64_t)found.QuadPart;atomic_store_explicit(&frequency,scale,memory_order_relaxed);}
    LARGE_INTEGER ticks;if(!QueryPerformanceCounter(&ticks) || ticks.QuadPart<0)vr_fail(17);
    return vr_time_scale((uint64_t)ticks.QuadPart,UINT64_C(1000000000),scale);
#elif defined(__APPLE__)
    static _Atomic uint64_t ratio;
    uint64_t scale=atomic_load_explicit(&ratio,memory_order_relaxed);
    if(!scale){mach_timebase_info_data_t found;if(mach_timebase_info(&found)!=KERN_SUCCESS || !found.numer || !found.denom)vr_fail(17);scale=((uint64_t)found.numer<<32)|found.denom;atomic_store_explicit(&ratio,scale,memory_order_relaxed);}
    return vr_time_scale(mach_continuous_time(),scale>>32,(uint32_t)scale);
#else
    struct timespec time;
    if(clock_gettime(CLOCK_BOOTTIME,&time)!=0 || time.tv_sec<0 || time.tv_nsec<0 || time.tv_nsec>=1000000000L)vr_fail(17);
    if((uint64_t)time.tv_sec>(UINT64_MAX-(uint64_t)time.tv_nsec)/UINT64_C(1000000000))vr_fail(17);
    return (uint64_t)time.tv_sec*UINT64_C(1000000000)+(uint64_t)time.tv_nsec;
#endif
}
int64_t vr_time_unix_millis(void) {
#ifdef _WIN32
    FILETIME time;GetSystemTimePreciseAsFileTime(&time);
    uint64_t ticks=((uint64_t)time.dwHighDateTime<<32)|time.dwLowDateTime;
    return (int64_t)(ticks/UINT64_C(10000))-INT64_C(11644473600000);
#else
    struct timespec time;if(clock_gettime(CLOCK_REALTIME,&time)!=0 || time.tv_nsec<0 || time.tv_nsec>=1000000000L)vr_fail(17);
    if(time.tv_sec>INT64_MAX/1000 || time.tv_sec<INT64_MIN/1000)vr_fail(17);
    int64_t base=(int64_t)time.tv_sec*1000,millis=time.tv_nsec/1000000;
    if(base>INT64_MAX-millis)vr_fail(17);
    return base+millis;
#endif
}
static void time_wait_until(uint64_t deadline) {
    for(;;){
        uint64_t now=vr_time_monotonic();if(now>=deadline)return;
#ifdef _WIN32
        uint64_t remaining=deadline-now;
        uint64_t millis=remaining/UINT64_C(1000000)+(remaining%UINT64_C(1000000)!=0);
        Sleep((DWORD)(millis>UINT32_MAX-1?UINT32_MAX-1:millis));
#elif defined(__APPLE__)
        uint64_t remaining=deadline-now;
        int queue=kqueue();if(queue<0)vr_fail(17);
        struct kevent timer,event;
        EV_SET(&timer,1,EVFILT_TIMER,EV_ADD|EV_ONESHOT,NOTE_NSECONDS|NOTE_MACH_CONTINUOUS_TIME,(intptr_t)(remaining>INT64_MAX?INT64_MAX:remaining),NULL);
        int count=kevent(queue,&timer,1,&event,1,NULL),saved_errno=errno;
        close(queue);
        if(count<0){if(saved_errno==EINTR)continue;vr_fail(17);}
        if(count!=1 || (event.flags&EV_ERROR))vr_fail(17);
#else
        struct timespec absolute={(time_t)(deadline/UINT64_C(1000000000)),(long)(deadline%UINT64_C(1000000000))};
        int error=clock_nanosleep(CLOCK_BOOTTIME,TIMER_ABSTIME,&absolute,NULL);
        if(error && error!=EINTR)vr_fail(17);
#endif
    }
}

/* SipHash-2-4 over bytes or strided u8 cells. Mathematical reference and test
   vectors: https://github.com/veorq/SipHash . No heap allocation is needed. */
typedef struct { const unsigned char *data; size_t stride; int utf16, reverse; size_t length; } HashInput;
static unsigned char hash_byte(HashInput in,size_t at) {
    if(in.utf16) {uint16_t unit=((const uint16_t *)in.data)[at/2];return (unsigned char)(at%2 ? unit>>8 : unit);}
    if(in.reverse)at=in.length-1-at;
    return in.data[at*in.stride];
}
static uint64_t rotate64(uint64_t value,unsigned shift) {return (value<<shift)|(value>>(64-shift));}
static void sip_round(uint64_t *a,uint64_t *b,uint64_t *c,uint64_t *d) {
    *a+=*b;*c+=*d;*b=rotate64(*b,13)^*a;*d=rotate64(*d,16)^*c;*a=rotate64(*a,32);
    *c+=*b;*a+=*d;*b=rotate64(*b,17)^*c;*d=rotate64(*d,21)^*a;*c=rotate64(*c,32);
}
static uint64_t hash_load_le64(const unsigned char *p) {
    uint64_t value; memcpy(&value,p,sizeof(value));
    const uint16_t one=1;
    if(*(const unsigned char *)&one) return value;
    return ((value & UINT64_C(0x00000000000000ff))<<56) |
           ((value & UINT64_C(0x000000000000ff00))<<40) |
           ((value & UINT64_C(0x0000000000ff0000))<<24) |
           ((value & UINT64_C(0x00000000ff000000))<<8)  |
           ((value & UINT64_C(0x000000ff00000000))>>8)  |
           ((value & UINT64_C(0x0000ff0000000000))>>24) |
           ((value & UINT64_C(0x00ff000000000000))>>40) |
           ((value & UINT64_C(0xff00000000000000))>>56);
}
static uint16_t hash_load_u16(const unsigned char *p) {
    uint16_t value; memcpy(&value,p,sizeof(value)); return value;
}
static int hash_host_little_endian(void) { const uint16_t one=1; return *(const unsigned char *)&one != 0; }
static uint64_t sip24_word(HashInput in,size_t offset) {
    if(in.utf16 && (in.length & 1u)==0) {
        const unsigned char *p=in.data+offset;
        if(hash_host_little_endian()) return hash_load_le64(p);
        uint64_t word=0;
        for(unsigned n=0;n<4;n++) word|=(uint64_t)hash_load_u16(p+2*n)<<(16*n);
        return word;
    }
    if(!in.utf16 && !in.reverse && in.stride==1) return hash_load_le64(in.data+offset);
    uint64_t word=0;
    for(unsigned j=0;j<8;j++) word|=(uint64_t)hash_byte(in,offset+j)<<(8*j);
    return word;
}
static uint64_t sip24(HashInput in,uint64_t k0,uint64_t k1) {
    uint64_t a=UINT64_C(0x736f6d6570736575)^k0,b=UINT64_C(0x646f72616e646f6d)^k1;
    uint64_t c=UINT64_C(0x6c7967656e657261)^k0,d=UINT64_C(0x7465646279746573)^k1;
    size_t end=in.length-in.length%8;
    for(size_t i=0;i<end;i+=8){
        const uint64_t word=sip24_word(in,i);
        d^=word;for(unsigned j=0;j<2;j++)sip_round(&a,&b,&c,&d);a^=word;
    }
    uint64_t tail=(uint64_t)(in.length&255)<<56;
    for(size_t j=0;j<in.length-end;j++)tail|=(uint64_t)hash_byte(in,end+j)<<(8*j);
    d^=tail;for(unsigned j=0;j<2;j++)sip_round(&a,&b,&c,&d);a^=tail;c^=255;
    for(unsigned j=0;j<4;j++)sip_round(&a,&b,&c,&d);
    return a^b^c^d;
}
static void hash_system_seed(unsigned char bytes[16]) {
#ifdef _WIN32
    if(BCryptGenRandom(NULL,bytes,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)vr_fail(13);
#elif defined(__APPLE__)
    arc4random_buf(bytes,16);
#else
    int fd;
    do {fd=open("/dev/urandom",O_RDONLY);}while(fd<0 && errno==EINTR);
    if(fd<0)vr_fail(13);
    size_t at=0;
    while(at<16){
        ssize_t got=read(fd,bytes+at,16-at);
        if(got<0 && errno==EINTR)continue;
        if(got<=0){close(fd);vr_fail(13);}at+=(size_t)got;
    }
    close(fd);
#endif
}
#ifdef _WIN32
static uint64_t hash_seed_process(void) {return (uint64_t)GetCurrentProcessId();}
#else
static uint64_t hash_seed_process(void) {return (uint64_t)getpid();}
#endif
static _Atomic int hash_seed_state; /* 0 empty, 1 filling, 2 ready */
static _Atomic uint64_t hash_seed_owner;
static _Atomic uint64_t hash_seed_counter;
static uint64_t hash_seed_base[2];
/* Read one system key per process. Each requested seed is a SipHash PRF of a
   counter and the process id under that key, so seeds remain unpredictable
   without a system RNG call for every short-lived map; a forked child draws
   a new key. */
void vr_hash_seed(void *output) {
    const uint64_t process=hash_seed_process();
    for(;;){
        int state=atomic_load_explicit(&hash_seed_state,memory_order_acquire);
        if(state==2 && atomic_load_explicit(&hash_seed_owner,memory_order_relaxed)==process)break;
        if(state!=1 && atomic_compare_exchange_weak_explicit(&hash_seed_state,&state,1,memory_order_acquire,memory_order_relaxed)){
            unsigned char bytes[16];hash_system_seed(bytes);
            memcpy(&hash_seed_base[0],bytes,8);memcpy(&hash_seed_base[1],bytes+8,8);
            atomic_store_explicit(&hash_seed_owner,process,memory_order_relaxed);
            atomic_store_explicit(&hash_seed_state,2,memory_order_release);
            break;
        }
    }
    const uint64_t counter=atomic_fetch_add_explicit(&hash_seed_counter,1,memory_order_relaxed);
    unsigned char block[17];memcpy(block,&counter,8);memcpy(block+8,&process,8);
    block[16]=0;const uint64_t k0=sip24((HashInput){block,1,0,0,17},hash_seed_base[0],hash_seed_base[1]);
    block[16]=1;const uint64_t k1=sip24((HashInput){block,1,0,0,17},hash_seed_base[0],hash_seed_base[1]);
    memcpy(output,&k0,8);memcpy((unsigned char *)output+8,&k1,8);
}
enum { HASH_RAW=0,HASH_F32=1,HASH_F64=2,HASH_STRING=3,HASH_BOOL=4,HASH_NULL=5,HASH_HANDLE=6 };
int32_t vr_str_eq(const VStr *a, const VStr *b);
static int hash_big_endian(void){const uint16_t one=1;return *(const unsigned char *)&one==0;}
/* Both hashPrimitive and the exact bundled std/hash implementation borrow
   the key's storage. String contents are hashed as little-endian UTF-16. */
uint64_t vr_hash_key(const void *value,int32_t kind,int32_t width,uint64_t k0,uint64_t k1) {
    unsigned char boolean;uint32_t f32;uint64_t f64;uintptr_t handle;
    HashInput in={(const unsigned char *)value,1,0,hash_big_endian(),(size_t)width};
    if(kind==HASH_STRING){
        const VStr *s;
        memcpy(&s, value, sizeof(s));
        in=(HashInput){(const unsigned char *)s->data,1,1,0,s->len*2};
    }
    else if(kind==HASH_NULL)in.length=0;
    else if(kind==HASH_BOOL){boolean=*(const unsigned char *)value&1;in=(HashInput){&boolean,1,0,0,1};}
    else if(kind==HASH_F32){float f;memcpy(&f,value,4);memcpy(&f32,value,4);if(f==0)f32=0;else if(isnan(f))f32=UINT32_C(0x7fc00000);in.data=(const unsigned char *)&f32;}
    else if(kind==HASH_F64){double f;memcpy(&f,value,8);memcpy(&f64,value,8);if(f==0)f64=0;else if(isnan(f))f64=UINT64_C(0x7ff8000000000000);in.data=(const unsigned char *)&f64;}
    else if(kind==HASH_HANDLE){handle=(uintptr_t)*(const void *const *)value;in.data=(const unsigned char *)&handle;}
    return sip24(in,k0,k1);
}
uint64_t vr_hash_bytes(const VArr *bytes,uint64_t k0,uint64_t k1) {return sip24((HashInput){bytes->data,bytes->width,0,0,bytes->len},k0,k1);}
int32_t vr_key_equal(const void *left,const void *right,int32_t kind,int32_t width) {
    if(kind==HASH_NULL)return 1;
    if(kind==HASH_BOOL)return (*(const unsigned char *)left&1)==(*(const unsigned char *)right&1);
    if(kind==HASH_STRING){const VStr *a=*(const VStr *const *)left,*b=*(const VStr *const *)right;return vr_str_eq(a,b);}
    if(kind==HASH_F32){float a,b;memcpy(&a,left,4);memcpy(&b,right,4);return a==b || (isnan(a)&&isnan(b));}
    if(kind==HASH_F64){double a,b;memcpy(&a,left,8);memcpy(&b,right,8);return a==b || (isnan(a)&&isnan(b));}
    if(kind==HASH_HANDLE)return *(const void *const *)left==*(const void *const *)right;
    return memcmp(left,right,(size_t)width)==0;
}
VStr *vr_str_new(const uint16_t *data, size_t len) {
    VStr *s = str_new_with_length(len);
    if (len) memcpy(s->data, data, len * sizeof(uint16_t));
    return s;
}
static VStr *str_share(const VStr *s) {
    VStr *copy=string_header_new();copy->len=s->len;copy->data=s->data;
    if(!str_payload_try_retain(copy->data)) {
        copy->data=str_payload_new(s->len);
        if(s->len)memcpy(copy->data,s->data,s->len*sizeof(uint16_t));
    }
    return copy;
}
VStr *vr_str_clone(const VStr *s) {
    if(!s)return NULL;
    return str_share(s);
}
/* A compiler-emitted literal is a read-only static header over a payload
   whose count never reaches one. Owning it shares that payload, but creates a
   new value rather than a copy of a program string. */
VStr *vr_str_literal(const VStr *literal) { return str_share(literal); }
void vr_str_drop(VStr *s) { if(s){str_payload_release(s->data);string_header_release(s);} }
/* The SDK checks the count and computes the final number of UTF-16
   units before entering this helper. Only copy complete, initialized
   ranges, including a partial final repetition for padStart / padEnd. */
VStr *vr_text_repeat_to(const VStr *fill,int32_t requested) {
    if(fill->len>INT32_MAX || requested==INT32_MIN)vr_fail(1);
    if(requested<0) {
        requested+=(int32_t)fill->len;
        if(requested<0)requested=0;
    }
    size_t length=(size_t)requested;
    if(length==fill->len)return str_share(fill);
    if(length<fill->len)return vr_str_new(fill->data,length);
    if(!fill->len)vr_fail(1);
    VStr *result=str_new_with_length(length);
    if(fill->len==1) {
        const uint16_t unit=fill->data[0];
        for(size_t i=0;i<length;i++)result->data[i]=unit;
        return result;
    }
    size_t written=fill->len;
    memcpy(result->data,fill->data,written*sizeof(uint16_t));
    while(written<length) {
        size_t remaining=length-written;
        size_t count=written<remaining?written:remaining;
        memcpy(result->data+written,result->data,count*sizeof(uint16_t));
        written+=count;
    }
    return result;
}
/* A range already selected by the checked SDK. Write into the final
   UTF-16 payload, including for edits with an aliased source or insert. */
VStr *vr_text_splice(const VStr *text, int32_t start, int32_t end, const VStr *insert) {
    if (start < 0 || end < start || (size_t)end > text->len ||
        text->len > INT32_MAX || insert->len > INT32_MAX) vr_fail(1);
    const size_t prefix = (size_t)start, suffix = text->len - (size_t)end;
    if (insert->len > INT32_MAX - (prefix + suffix)) vr_fail(1);
    if (prefix + suffix == 0) return str_share(insert);
    if (start == end && !insert->len) return str_share(text);
    VStr *out = str_new_with_length(prefix + insert->len + suffix);
    if (prefix) memcpy(out->data, text->data, prefix * sizeof(uint16_t));
    if (insert->len) memcpy(out->data + prefix, insert->data, insert->len * sizeof(uint16_t));
    if (suffix) memcpy(out->data + prefix + insert->len, text->data + end, suffix * sizeof(uint16_t));
    return out;
}
/* replaceAll performs its first search in the normal SDK path. For patterns
   of zero or one UTF-16 unit we know all matches are independent. Count
   expansion before allocating; no partially initialized string escapes. */
VStr *vr_text_replace_units(const VStr *text, const VStr *needle,
                            const VStr *replacement, int32_t first) {
    const size_t n = text->len, width = replacement->len;
    if (n > INT32_MAX || width > INT32_MAX || needle->len > 1 ||
        first < 0 || (size_t)first > n) vr_fail(1);
    const uint16_t *input = text->data, *insert = replacement->data;
    if (!needle->len) {
        if (first) vr_fail(1);
        if (!width) return str_share(text);
        if (width > (INT32_MAX - n) / (n + 1)) vr_fail(1);
        VStr *result = str_new_with_length(n + (n + 1) * width);
        uint16_t *out = result->data;
        if (width == 1) {
            for (size_t i = 0; i < n; ++i) {
                out[2 * i] = insert[0];
                out[2 * i + 1] = input[i];
            }
            out[2 * n] = insert[0];
        } else {
            for (size_t i = 0; i < n; ++i) {
                memcpy(out, insert, width * sizeof *out);
                out += width;
                *out++ = input[i];
            }
            memcpy(out, insert, width * sizeof *out);
        }
        return result;
    }

    const size_t start = (size_t)first;
    const uint16_t target = needle->data[0];
    if (start == n || input[start] != target) vr_fail(1);
    if (width == 1) {
        const uint16_t value = insert[0];
        if (target == value) return str_share(text);
        VStr *result = str_new_with_length(n);
        uint16_t *out = result->data;
        if (start) memcpy(out, input, start * sizeof *out);
        for (size_t i = start; i < n; ++i) out[i] = input[i] == target ? value : input[i];
        return result;
    }

    size_t hits = 0;
    for (size_t i = start; i < n; ++i) hits += input[i] == target;
    const size_t kept = n - hits;
    if (width && hits > (INT32_MAX - kept) / width) vr_fail(1);
    VStr *result = str_new_with_length(kept + hits * width);
    uint16_t *out = result->data;
    if (start) memcpy(out, input, start * sizeof *out);
    size_t at = start;
    if (!width) {
        for (size_t i = start; i < n; ++i) {
            if (input[i] != target) out[at++] = input[i];
        }
    } else {
        for (size_t i = start; i < n; ++i) {
            if (input[i] != target) {
                out[at++] = input[i];
            } else {
                memcpy(out + at, insert, width * sizeof *out);
                at += width;
            }
        }
    }
    return result;
}
VStr *vr_str_concat(const VStr *a, const VStr *b) {
    if (a->len > SIZE_MAX - b->len) vr_fail(4);
    VStr *s=str_new_with_length(a->len+b->len);
    if (a->len) memcpy(s->data, a->data, a->len * sizeof(uint16_t));
    if (b->len) memcpy(s->data + a->len, b->data, b->len * sizeof(uint16_t));
    return s;
}
/* Template lowering passes every decoded literal and converted interpolation
   as one pointer array. One result allocation avoids repeated copies. */
VStr *vr_text_concat_parts(const VStr *const *parts, uint64_t count) {
    if (!parts && count) vr_fail(1);
    size_t total = 0;
    for (uint64_t index = 0; index < count; index++) {
        const VStr *part = parts[index];
        if (!part) vr_fail(1);
        if (part->len > INT32_MAX - total) vr_fail(4);
        total += part->len;
    }
    VStr *result = str_new_with_length(total);
    size_t offset = 0;
    for (uint64_t index = 0; index < count; index++) {
        const VStr *part = parts[index];
        if (part->len) {
            memcpy(result->data + offset, part->data, part->len * sizeof(uint16_t));
            offset += part->len;
        }
    }
    return result;
}
/* The checked join borrows an array of owned string pointers and a separator.
   Size the result before copying any payload. */
__attribute__((visibility("hidden")))
VStr *vr_text_join(const VArr *items, const VStr *separator) {
    if (!items || items->width != sizeof(VStr *) || items->len > INT32_MAX || !separator) vr_fail(1);
    const VStr *const *parts = (const VStr *const *)items->data;
    const size_t count = items->len;
    if (!separator->len || count < 2) return vr_text_concat_parts(parts, count);
    if (separator->len > INT32_MAX / (count - 1)) vr_fail(4);
    size_t total = separator->len * (count - 1);
    for (size_t i = 0; i < count; i++) {
        if (!parts[i]) vr_fail(1);
        if (parts[i]->len > INT32_MAX - total) vr_fail(4);
        total += parts[i]->len;
    }
    VStr *result = str_new_with_length(total);
    uint16_t *out = result->data;
    const size_t separator_bytes = separator->len * sizeof(uint16_t);
    for (size_t i = 0; i < count; i++) {
        const VStr *part = parts[i];
        if (i) {
            memcpy(out, separator->data, separator_bytes);
            out += separator->len;
        }
        if (part->len) {
            memcpy(out, part->data, part->len * sizeof(uint16_t));
            out += part->len;
        }
    }
    return result;
}
int32_t vr_str_len(const VStr *s) { if (s->len > INT32_MAX) vr_fail(1); return (int32_t)s->len; }
/* Shared payloads are equal without comparing units. */
int32_t vr_str_eq(const VStr *a, const VStr *b) {
    if(a->len!=b->len)return 0;
    if(!a->len || a->data==b->data)return 1;
    return memcmp(a->data,b->data,a->len*sizeof(uint16_t))==0;
}
int32_t vr_str_eq_units(const VStr *text, const uint16_t *units, uint64_t length) { return text->len == length && (!length || memcmp(text->data,units,(size_t)length*sizeof(uint16_t)) == 0); }
int32_t vr_str_compare(const VStr *a,const VStr *b) {
    size_t n=a->len < b->len ? a->len : b->len;
    for(size_t i=0;i<n;i++) {
        if(a->data[i] < b->data[i]) return -1;
        if(a->data[i] > b->data[i]) return 1;
    }
    return a->len < b->len ? -1 : a->len > b->len ? 1 : 0;
}
/* A storage primitive for a collection of UTF-16 fragments. The library
   chooses the fragments; this routine allocates and fills one result buffer. */
VStr *vr_text_from_units(const VArr *units) {
    if(!units || units->width!=8 || units->len>INT32_MAX)vr_fail(5);
    VStr *result=str_new_with_length(units->len);
    for(size_t i=0;i<units->len;i++) {
        uint16_t unit;memcpy(&unit,units->data+i*units->width,sizeof(unit));
        result->data[i]=unit;
    }
    return result;
}
VStr *vr_str_get(const VStr *s, int32_t i) {
    if (i < 0 || (size_t)i >= s->len) return NULL;
    return vr_str_new(s->data + i, 1);
}
int32_t vr_str_code_unit(const VStr *value) {
    if (value->len != 1) vr_fail(6);
    return (int32_t)value->data[0];
}
void vr_str_set_code_unit(VStr *s, int32_t i, int32_t unit) {
    if (i < 0 || (size_t)i >= s->len) vr_fail(3);
    if (unit < 0 || unit > UINT16_MAX) vr_fail(6);
    str_ensure_unique(s);
    s->data[i] = (uint16_t)unit;
}
void vr_str_set(VStr *s, int32_t i, const VStr *value) {
    if (i < 0 || (size_t)i >= s->len) vr_fail(3);
    if (value->len != 1) vr_fail(6);
    uint16_t unit=value->data[0];
    str_ensure_unique(s);
    s->data[i] = unit;
}
VArr *vr_arr_new(const void *data, size_t len, size_t width, VClone clone, VDrop drop) {
    if (len > INT32_MAX || width == 0) vr_fail(4);
    if(len && len>SIZE_MAX/width)vr_fail(4);
    size_t bytes=len*width,offset=array_inline_offset();
    int inline_data=bytes<=VR_INLINE_ARRAY_LIMIT;
    size_t tail=inline_data && bytes>VR_ARRAY_FLOOR?bytes:VR_ARRAY_FLOOR;
    if(tail > VR_ARRAY_FLOOR && tail < VR_SMALL_BUFFER)tail=VR_SMALL_BUFFER;
    if(offset>SIZE_MAX-tail)vr_fail(4);
    VArr *a=take_array(inline_data?bytes:0);
    if(!a)a=allocate(1,offset+tail);
    a->len=a->cap=len;a->width=width;a->clone=clone;a->drop=drop;
    a->data=inline_data?array_inline_data(a):allocate(len,width);
    if(!inline_data) {
        array_set_front(a,0);
        array_set_block_size(a,bytes);
    }
    if(len && data)memcpy(a->data,data,bytes);
    return a;
}
/* Generated callbacks perform only structural copy/drop. Arrays and erased
   boxes share one work queue so mixed recursive values do not use native
   recursion. Borrowed box sources may point into live native stack storage. */
typedef struct { size_t width; VClone clone; VDrop drop; } VType;
typedef struct {
    const VType *type;
    uintptr_t drop_next;
    _Alignas(max_align_t) unsigned char data[];
} VBox;
/* Explicit single-thread shared identity. One implicit weak reference keeps
   the header alive until the last strong payload has finished dropping. */
typedef struct {
    const VType *type;
    size_t strong, weak;
    intptr_t borrowed;
    uintptr_t drop_next;
    _Alignas(max_align_t) unsigned char data[];
} VShared;
_Static_assert(offsetof(VShared,data)%_Alignof(max_align_t)==0,"shared payload alignment");
void *vr_shared_new(const VType *type) {
    if(!type || !type->clone || !type->drop || type->width>SIZE_MAX - offsetof(VShared,data)) vr_fail(4);
    VShared *s=allocate(offsetof(VShared,data)+type->width,1);
    s->type=type;s->strong=1;s->weak=1;s->borrowed=0;s->drop_next=0;
    memset(s->data,0,type->width);return s;
}
void *vr_shared_data(VShared *s) {if(!s || !s->strong)vr_fail(12);return s->data;}
void *vr_shared_clone(VShared *s) {
    if(s){if(!s->strong)vr_fail(12);if(s->strong==SIZE_MAX)vr_fail(4);s->strong++;}return s;
}
void *vr_shared_clone_in(VShared *s,void *context) {(void)context;return vr_shared_clone(s);}
void *vr_weak_clone(VShared *s) {if(s){if(!s->weak)vr_fail(12);if(s->weak==SIZE_MAX)vr_fail(4);s->weak++;}return s;}
void *vr_weak_clone_in(VShared *s,void *context) {(void)context;return vr_weak_clone(s);}
void *vr_weak_upgrade(VShared *s) {return s && s->strong ? vr_shared_clone(s) : NULL;}
void vr_weak_drop(VShared *s) {if(s){if(!s->weak)vr_fail(12);s->weak--;if(!s->weak){if(s->strong)vr_fail(12);free(s);}}}
void vr_weak_drop_in(VShared *s,void *context) {(void)context;vr_weak_drop(s);}
_Static_assert(offsetof(VBox,data)%_Alignof(max_align_t)==0,"Teyra box payload alignment");
enum { WORK_ARRAY, WORK_BOX };
typedef struct { int kind; const void *source; void *target; } OwnershipJob;
/* A single pending array or box copy fits in the existing three-word
   context. Spill to an iterative work list only when a second job arrives.
   Generated code tests the last word for zero, including across FFI calls. */
enum { ONE_ARRAY = 1, ONE_BOX = 2, FIRST_WORK_CAPACITY = 16 };
typedef struct {
    union {
        struct { OwnershipJob *items; size_t len; };
        struct { const void *source; void *target; };
        uintptr_t drop_head;
    };
    size_t cap;
} ArrayWork;
_Static_assert(sizeof(ArrayWork)==24 && offsetof(ArrayWork,cap)==16, "Teyra ownership work context ABI");
static OwnershipJob single_job(const ArrayWork *work) {
    return (OwnershipJob){work->cap==ONE_ARRAY ? WORK_ARRAY : WORK_BOX,work->source,work->target};
}
static void ownership_job(ArrayWork *work,int kind,const void *source,void *target) {
    if(work->cap==SIZE_MAX)vr_fail(8);
    if(!work->cap) {
        work->source=source;work->target=target;
        work->cap=kind==WORK_ARRAY ? ONE_ARRAY : ONE_BOX;
        return;
    }
    if(work->cap==ONE_ARRAY || work->cap==ONE_BOX) {
        OwnershipJob first=single_job(work);
        work->items=allocate(FIRST_WORK_CAPACITY,sizeof(OwnershipJob));
        work->items[0]=first;work->len=1;work->cap=FIRST_WORK_CAPACITY;
    }
    if(work->len==work->cap) {
        if(work->cap>SIZE_MAX/2/sizeof(OwnershipJob)) vr_fail(4);
        size_t cap=work->cap*2;
        OwnershipJob *items=realloc(work->items,cap*sizeof(OwnershipJob));if(!items) vr_fail(4);
        work->items=items;work->cap=cap;
    }
    work->items[work->len++]=(OwnershipJob){kind,source,target};
}
static VBox *box_header(void *data) {return (VBox *)((unsigned char *)data - offsetof(VBox,data));}
void *vr_box_new(const VType *type) {
    if(!type || !type->clone || !type->drop || type->width>SIZE_MAX - offsetof(VBox,data)) vr_fail(4);
    VBox *box=allocate(offsetof(VBox,data)+type->width,1);box->type=type;box->drop_next=0;
    memset(box->data,0,type->width);return box->data;
}
void *vr_box_clone_in(const void *data,const VType *type,void *context) {
    if(!data)return NULL;
    void *copy=vr_box_new(type);ownership_job(context,WORK_BOX,data,copy);return copy;
}
void *vr_box_clone_self_in(const void *data,void *context) {
    if(!data)return NULL;
    return vr_box_clone_in(data,box_header((void *)data)->type,context);
}
/* Dropping uniquely owned values must not need another allocation. Array
   capacity is dead after ownership transfers to drop; boxes keep a next slot
   in their aligned prefix. Two low pointer bits distinguish header kinds. */
_Static_assert(_Alignof(VArr)>=4 && _Alignof(VBox)>=4 && _Alignof(VShared)>=4,"ownership header tagging alignment");
static ArrayWork *drop_work(void *context) {
    ArrayWork *work=context;
    if(work->cap!=0 && work->cap!=SIZE_MAX)vr_fail(8);
    work->cap=SIZE_MAX;return work;
}
void vr_box_drop_in(void *data,void *context) {
    if(!data)return;
    ArrayWork *work=drop_work(context);VBox *box=box_header(data);
    box->drop_next=work->drop_head;work->drop_head=(uintptr_t)box|1;
}
void vr_shared_drop_in(VShared *s,void *context) {
    if(!s)return;
    if(!s->strong)vr_fail(12);
    if(--s->strong)return;
    if(s->borrowed)vr_fail(12);
    ArrayWork *work=drop_work(context);
    s->drop_next=work->drop_head;work->drop_head=(uintptr_t)s|2;
}
void vr_box_forget(void *data) {if(data)free(box_header(data));}
VArr *vr_arr_clone_in(const VArr *a,void *context) {
    if(!a) return NULL;
    VArr *b=vr_arr_new(NULL,a->len,a->width,a->clone,a->drop);
    if(!a->len)return b;
    if(!a->clone){memcpy(b->data,a->data,a->len*a->width);return b;}
    ownership_job(context,WORK_ARRAY,a,b);return b;
}
__attribute__((noinline)) static void drain_clone_work(void *context) {
    ArrayWork *work=context;if(work->cap==SIZE_MAX)vr_fail(8);
    while(work->cap) {
        OwnershipJob job;
        if(work->cap==ONE_ARRAY || work->cap==ONE_BOX) {
            job=single_job(work);
            *work=(ArrayWork){0};
        } else {
            if(!work->len) {
                free(work->items);*work=(ArrayWork){0};break;
            }
            job=work->items[--work->len];
        }
        if(job.kind==WORK_ARRAY) {
            const VArr *source=job.source;VArr *target=job.target;
            if(!source->clone){if(source->len)memcpy(target->data,source->data,source->len*source->width);continue;}
            VClone clone=source->clone;
            const size_t width=source->width;
            const unsigned char *input=source->data;
            unsigned char *output=target->data;
            for(size_t left=source->len;left>0;left--,input+=width,output+=width)clone(output,input,context);
        } else {
            VBox *box=box_header(job.target);box->type->clone(box->data,job.source,context);
        }
    }
}
void vr_clone_finish(void *context) {
    ArrayWork *work=context;
    if(work->cap)drain_clone_work(context);
}
VArr *vr_arr_clone(const VArr *a) {
    ArrayWork work={0};VArr *b=vr_arr_clone_in(a,&work);vr_clone_finish(&work);return b;
}
void *vr_box_clone(const void *data,const VType *type) {
    ArrayWork work={0};void *copy=vr_box_clone_in(data,type,&work);vr_clone_finish(&work);return copy;
}
void *vr_box_clone_self(const void *data) {
    ArrayWork work={0};void *copy=vr_box_clone_self_in(data,&work);vr_clone_finish(&work);return copy;
}
void vr_arr_drop_in(VArr *a,void *context) {
    if(!a)return;
    ArrayWork *work=context;
    if(work->cap!=0 && work->cap!=SIZE_MAX)vr_fail(8);
    if(!a->drop || !a->len){array_release(a);return;}
    work->cap=SIZE_MAX;
    a->drop_next=work->drop_head;
    work->drop_head=(uintptr_t)a;
}
/* A structural callback can queue children but cannot mutate
   the header whose array owns the elements. */
static void drop_array_elements(const VArr *array,void *context) {
    VDrop drop=array->drop;
    if(!drop)return;
    const size_t width=array->width;
    unsigned char *element=array->data;
    for(size_t left=array->len;left>0;left--,element+=width)drop(element,context);
}
__attribute__((noinline)) static void drain_drop_work(void *context) {
    ArrayWork *work=context;
    if(work->cap!=0 && work->cap!=SIZE_MAX)vr_fail(8);
    while(work->drop_head) {
        uintptr_t current=work->drop_head;
        if((current&3)==1) {
            VBox *box=(VBox *)(current & ~(uintptr_t)3);work->drop_head=box->drop_next;
            box->type->drop(box->data,context);free(box);
        } else if((current&3)==2) {
            VShared *s=(VShared *)(current & ~(uintptr_t)3);work->drop_head=s->drop_next;
            s->type->drop(s->data,context);vr_weak_drop(s);
        } else if(current&3) {
            vr_fail(8);
        } else {
            VArr *a=(VArr *)current;work->drop_head=a->drop_next;
            drop_array_elements(a,context);
            array_release(a);
        }
    }
    *work=(ArrayWork){0};
}
void vr_drop_finish(void *context) {
    ArrayWork *work=context;
    if(work->cap)drain_drop_work(context);
}
void vr_arr_drop(VArr *a) {ArrayWork work={0};vr_arr_drop_in(a,&work);vr_drop_finish(&work);}
void vr_box_drop(void *data) {ArrayWork work={0};vr_box_drop_in(data,&work);vr_drop_finish(&work);}
void vr_shared_drop(VShared *s) {
    if(!s)return;
    if(s->strong>1){s->strong--;return;}
    ArrayWork work={0};vr_shared_drop_in(s,&work);vr_drop_finish(&work);
}
void *vr_shared_borrow(VShared *s,int32_t writing) {
    if(!s || !s->strong)vr_fail(12);
    if(writing ? s->borrowed!=0 : s->borrowed<0)vr_fail(11);
    if(!writing && s->borrowed==INTPTR_MAX)vr_fail(4);
    vr_shared_clone(s);s->borrowed=writing ? -1 : s->borrowed+1;return s->data;
}
void vr_shared_end(VShared *s,int32_t writing) {
    if(!s || (writing ? s->borrowed!=-1 : s->borrowed<=0))vr_fail(12);
    s->borrowed=writing ? 0 : s->borrowed-1;vr_shared_drop(s);
}
/* Context identities are immutable and never reused within this runtime.
   Frames pin owned typed cells; null is a masking barrier, not a T value. */
typedef struct ContextFrame {struct ContextFrame *previous;uint64_t id;VShared *cell;} ContextFrame;
_Static_assert(sizeof(ContextFrame)==24 && _Alignof(ContextFrame)==8,"context frame ABI");
/* macOS keeps dylibs with native TLS alive after dlclose. The current dev
   entry is synchronous and cannot spawn threads, so its generation-local head
   must not register TLS. A threaded dev host needs a host-owned TLS service. */
#ifdef TEYRA_DEV_MODULE
#define VR_THREAD_LOCAL
#else
#define VR_THREAD_LOCAL _Thread_local
#endif
/* Frames stay in the stack that owns them. Cache a pointer (or an absent
   binding), never a borrowed cell, so replacement observes the new cell.
   Push/pop invalidate exactly one bucket; execution switches must invalidate
   every borrowed frame before its original stack is released. */
enum { CONTEXT_SLOTS = 64 };
typedef struct { uint64_t id; ContextFrame *frame; } ContextSlot;
typedef struct {
    ContextFrame *head;
    uint64_t present;
    ContextSlot slots[CONTEXT_SLOTS];
} ContextIndex;
static VR_THREAD_LOCAL ContextIndex context_index;
#define context_head (context_index.head)
static ContextSlot *context_slot(uint64_t id){return &context_index.slots[id&(CONTEXT_SLOTS-1)];}
_Static_assert(CONTEXT_SLOTS==64,"one bit per context index entry");
static uint64_t context_bit(uint64_t id){return UINT64_C(1)<<(id&(CONTEXT_SLOTS-1));}
static void globals_invalidate(void);
static void context_switch(ContextFrame *head){
    if(context_head!=head){
        context_head=head;
        globals_invalidate();
        context_index.present=0;
    }
}
typedef struct {void (*code)(void *);void *environment;} ContextDefaultCleanup;
typedef struct ContextDefault {ContextFrame frame;void *cleanup;struct ContextDefault *next;int closing;} ContextDefault;
static VR_THREAD_LOCAL ContextDefault *context_defaults;
static VR_THREAD_LOCAL int context_defaults_closing;
/* The verified scalar helpers pass the address of their exact, specialized
   cell accessor. This is an instance-local key, not an offset into an SDK
   structure. Hold only a weak handle and return an owned reference on a hit.
   Changing or switching any binding invalidates the thread's whole index.
   Entries are bounded, and evicted or released when the thread shuts down. */
typedef struct { const void *key; VShared *cell; } GlobalSlot;
static VR_THREAD_LOCAL struct {
    uint64_t present;
    GlobalSlot slots[CONTEXT_SLOTS];
} global_index;
static void globals_invalidate(void){ global_index.present=0; }
static size_t global_index_for(const void *key) {
    uintptr_t bits=(uintptr_t)key;
    return ((bits>>3)^(bits>>10)^(bits>>16))&(CONTEXT_SLOTS-1);
}
VShared *vr_global_lookup(const void *key) {
    size_t index=global_index_for(key);
    GlobalSlot *slot=&global_index.slots[index];
    if(!(global_index.present&(UINT64_C(1)<<index)) || slot->key!=key)return NULL;
    return vr_weak_upgrade(slot->cell);
}
void vr_global_remember(const void *key,VShared *value) {
    if(!key || !value || !value->strong)vr_fail(14);
    if(context_defaults_closing)return;
    size_t index=global_index_for(key);
    GlobalSlot *slot=&global_index.slots[index];
    if(slot->cell!=value) {
        vr_weak_drop(slot->cell);
        slot->cell=vr_weak_clone(value);
    }
    slot->key=key;
    global_index.present|=UINT64_C(1)<<index;
}
static void globals_finish(void) {
    globals_invalidate();
    for(size_t i=0;i<CONTEXT_SLOTS;i++){
        vr_weak_drop(global_index.slots[i].cell);
        global_index.slots[i]=(GlobalSlot){0};
    }
}
_Static_assert(sizeof(ContextDefaultCleanup)==16 && offsetof(ContextDefaultCleanup,environment)==8,"default context cleanup ABI");
#define CONTEXT_LOCAL (UINT64_C(1)<<63)
#define CONTEXT_SYNC (UINT64_C(1)<<62)
static _Atomic uint64_t context_next=1;
typedef struct ContextTypeKey {const VType *type;uint64_t id;int local;struct ContextTypeKey *next;} ContextTypeKey;
/* Keys stay immutable from publication until runtime shutdown. Shard the
   read path by descriptor so lookups do not take a process-wide spin lock.
   Misses serialize and recheck under the insertion lock. */
enum { CONTEXT_KEY_BUCKETS = 256 };
static _Atomic(ContextTypeKey *) context_keys[CONTEXT_KEY_BUCKETS];
static atomic_flag context_key_lock=ATOMIC_FLAG_INIT;
uint64_t vr_context_key(void) {
    uint64_t current=atomic_load_explicit(&context_next,memory_order_relaxed);
    for(;;){
        if(current>=CONTEXT_SYNC || !current)vr_fail(4);
        if(atomic_compare_exchange_weak_explicit(&context_next,&current,current+1,memory_order_relaxed,memory_order_relaxed))return current;
    }
}
static uint64_t context_type_key(const VType *type,int local) {
    if(!type || !type->clone || !type->drop)vr_fail(14);
    const uintptr_t slot=(((uintptr_t)type>>3)+(unsigned)local*89u)&(CONTEXT_KEY_BUCKETS-1);
    ContextTypeKey *seen=atomic_load_explicit(&context_keys[slot],memory_order_acquire);
    for(ContextTypeKey *key=seen;key;key=key->next)
        if(key->type==type && key->local==local)return key->id;
    while(atomic_flag_test_and_set_explicit(&context_key_lock,memory_order_acquire)){}
    ContextTypeKey *head=atomic_load_explicit(&context_keys[slot],memory_order_relaxed);
    for(ContextTypeKey *key=head;key!=seen;key=key->next)if(key->type==type && key->local==local){
        uint64_t id=key->id;atomic_flag_clear_explicit(&context_key_lock,memory_order_release);return id;
    }
    ContextTypeKey *key=allocate(1,sizeof(ContextTypeKey));
    key->type=type;
    key->local=local;
    key->id=vr_context_key()|(local?CONTEXT_LOCAL:0)|(local==2?CONTEXT_SYNC:0);
    key->next=head;
    atomic_store_explicit(&context_keys[slot],key,memory_order_release);
    uint64_t id=key->id;atomic_flag_clear_explicit(&context_key_lock,memory_order_release);return id;
}
uint64_t vr_context_type_key(const VType *type){return context_type_key(type,0);}
uint64_t vr_context_type_local_key(const VType *type){return context_type_key(type,1);}
uint64_t vr_context_type_sync_key(const VType *type){return context_type_key(type,2);}
void vr_context_enter(ContextFrame *frame,uint64_t id,VShared *cell) {
    if(!frame || !id || (cell && !cell->strong))vr_fail(14);
    globals_invalidate();
    frame->previous=context_head;frame->id=id;frame->cell=vr_shared_clone(cell);context_head=frame;
    *context_slot(id)=(ContextSlot){id,frame};
    context_index.present|=context_bit(id);
}
void vr_context_leave(ContextFrame *frame) {
    if(!frame || context_head!=frame)vr_fail(14);
    globals_invalidate();
    *context_slot(frame->id)=(ContextSlot){0};
    VShared *cell=frame->cell;context_head=frame->previous;frame->previous=NULL;frame->cell=NULL;frame->id=0;
    vr_shared_drop(cell);
}
int32_t vr_context_init_default(uint64_t id,VShared *cell,const VType *type,void *body) {
    if(!id || !cell || !cell->strong || !type || type->width!=sizeof(ContextDefaultCleanup) || !body)vr_fail(14);
    ContextDefaultCleanup callback;memcpy(&callback,body,sizeof(callback));if(!callback.code)vr_fail(7);
    int exists=context_defaults_closing || (id&CONTEXT_LOCAL);
    for(ContextDefault *entry=context_defaults;entry && !exists;entry=entry->next)if(entry->frame.id==id)exists=1;
    if(exists){ArrayWork work={0};type->drop(body,&work);vr_drop_finish(&work);return 0;}
    ContextDefault *entry=allocate(1,sizeof(ContextDefault));
    globals_invalidate();
    entry->next=context_defaults;entry->closing=0;
    entry->frame=(ContextFrame){context_defaults?&context_defaults->frame:NULL,id,vr_shared_clone(cell)};
    entry->cleanup=vr_box_new(type);memcpy(entry->cleanup,body,type->width);context_defaults=entry;
    *context_slot(id)=(ContextSlot){0};return 1;
}
int32_t vr_context_clear_default(uint64_t id) {
    if(!id)vr_fail(14);if(context_defaults_closing)return 0;
    ContextDefault *entry=context_defaults;while(entry && entry->frame.id!=id)entry=entry->next;
    if(!entry || entry->closing)return 0;entry->closing=1;
    ContextFrame *previous=context_head;ContextDefaultCleanup callback;
    memcpy(&callback,entry->cleanup,sizeof(callback));callback.code(callback.environment);
    if(context_head!=previous)vr_fail(14);
    ContextDefault **link=&context_defaults;ContextDefault *parent=NULL;
    while(*link && *link!=entry){parent=*link;link=&(*link)->next;}
    globals_invalidate();
    if(!*link)vr_fail(14);*link=entry->next;
    if(parent)parent->frame.previous=entry->next?&entry->next->frame:NULL;
    *context_slot(id)=(ContextSlot){0};
    vr_box_drop(entry->cleanup);vr_shared_drop(entry->frame.cell);free(entry);return 1;
}
static ContextFrame *context_find(uint64_t id) {
    if(context_head && context_head->id==id)return context_head;
    if(!context_head && !context_defaults)return NULL;
    ContextSlot *slot=context_slot(id);
    if((context_index.present&context_bit(id)) && slot->id==id)return slot->frame;
    context_index.present|=context_bit(id);
    for(int chain=0;chain<2;chain++){
        ContextFrame *first=chain?(context_defaults?&context_defaults->frame:NULL):context_head;
        for(ContextFrame *frame=first;frame;frame=frame->previous)if(frame->id==id){
            *slot=(ContextSlot){id,frame};
            return frame;
        }
    }
    *slot=(ContextSlot){id,NULL};
    return NULL;
}
void *vr_context_lookup(uint64_t id,const VType *type) {
    if(!id || !type)vr_fail(14);
    ContextFrame *frame=context_find(id);if(!frame || !frame->cell)return NULL;
    VShared *cell=frame->cell;if(!cell->strong || cell->type!=type)vr_fail(14);return cell;
}
/* Bindings are immutable to inherited snapshots. Rebinding replaces the cell
   in this execution only; explicit Shared payloads retain their own identity. */
void vr_context_assign(uint64_t id,const VType *type,const void *value) {
    if(!id || !type || !value)vr_fail(14);
    ContextFrame *frame=context_find(id);if(!frame)vr_fail(14);
    VShared *old=frame->cell;if(!old || !old->strong || old->type!=type)vr_fail(14);
    if(old->borrowed)vr_fail(11);
    globals_invalidate();
    VShared *cell=vr_shared_new(type);memcpy(cell->data,value,type->width);frame->cell=cell;vr_shared_drop(old);
}
/* Worker-local defaults own the same cells and closures as main-thread
   defaults. The type ID registry, however, is shared by all live threads. */
static void context_finish_thread(void) {
    if(context_head || context_defaults_closing)vr_fail(14);
    context_defaults_closing=1;
    globals_finish();
    for(ContextDefault *entry=context_defaults;entry;entry=entry->next){
        ContextDefaultCleanup callback;memcpy(&callback,entry->cleanup,sizeof(callback));callback.code(callback.environment);
        if(context_head)vr_fail(14);
    }
    while(context_defaults){
        ContextDefault *entry=context_defaults;
        context_defaults=entry->next;
        *context_slot(entry->frame.id)=(ContextSlot){0};
        vr_box_drop(entry->cleanup);vr_shared_drop(entry->frame.cell);free(entry);
    }
    context_index.present=0;
}
static void context_finish(void) {
    context_finish_thread();
    /* All workers have stopped before vr_runtime_end. */
    for(size_t i=0;i<CONTEXT_KEY_BUCKETS;i++){
        ContextTypeKey *key=atomic_exchange_explicit(&context_keys[i],NULL,memory_order_relaxed);
        while(key){ContextTypeKey *next=key->next;free(key);key=next;}
    }
}
/* The runtime installs task context at every continuation and lifecycle hook.
   Waiting tasks remain owned, but are absent from the runnable queue. */
typedef struct { _Bool (*code)(void *); void *environment; } TaskCallback;
typedef struct { int32_t (*code)(void *); void *environment; } TaskStepCallback;
typedef struct { void (*code)(void *); void *environment; } TaskFinishCallback;
typedef struct { void (*code)(void *,uint64_t); void *environment; } TaskObserverCallback;
_Static_assert(sizeof(TaskObserverCallback)==16 && offsetof(TaskObserverCallback,environment)==8,"task observer ABI");
_Static_assert(sizeof(TaskCallback)==16 && sizeof(TaskStepCallback)==16 && sizeof(TaskFinishCallback)==16 && offsetof(TaskCallback,environment)==8,"task callback ABI");
typedef struct TaskFinalizer {struct TaskFinalizer *next;void *callback;uint64_t id;} TaskFinalizer;
enum {TASK_QUEUED,TASK_RUNNING,TASK_WAITING,TASK_FINISHING,TASK_CAPTURE_WAIT};
typedef struct VTask {
    struct VTask *next,*all_next,*cancel_next;
    struct VTask *capture_owner;
    size_t captures;
    uint64_t id,trigger,deadline;
    size_t timer_index;
    void *callback;
    ContextFrame *bindings;
    size_t count;
    TaskFinalizer *finalizers,*finalizers_tail;
    int cancelled,stepping,state,woken;
} VTask;
static VR_THREAD_LOCAL VTask *task_head,*task_tail,*task_current,*task_all;
static VR_THREAD_LOCAL int task_running;
static VR_THREAD_LOCAL void *task_observer;
static VR_THREAD_LOCAL size_t task_constructing;
static VR_THREAD_LOCAL int task_cancelling;
static VR_THREAD_LOCAL VTask *task_cancel_head,*task_cancel_tail,*task_capture_owner;
static void task_cancel_drain(void);
void vr_task_construct_enter(void){if(task_constructing==SIZE_MAX)vr_fail(15);task_constructing++;}
void vr_task_construct_leave(void){if(!task_constructing || task_capture_owner)vr_fail(15);task_constructing--;if(!task_constructing)task_cancel_drain();}

/* Optional std task-group hook; unused programs own no observer or group code. */
int32_t vr_task_observe(const VType *type,void *body){
    if(!type || type->width!=sizeof(TaskObserverCallback) || !body)vr_fail(15);
    TaskObserverCallback callback;memcpy(&callback,body,sizeof(callback));if(!callback.code)vr_fail(7);
    if(task_observer){ArrayWork work={0};type->drop(body,&work);vr_drop_finish(&work);return 0;}
    task_observer=vr_box_new(type);memcpy(task_observer,body,type->width);return 1;
}

static void context_capture(ContextFrame **bindings,size_t *length) {
    size_t count=0;
    for(int chain=0;chain<2;chain++){
    ContextFrame *first=chain?(context_defaults?&context_defaults->frame:NULL):context_head;
    for(ContextFrame *frame=first;frame;frame=frame->previous){
        if(frame->id&CONTEXT_LOCAL)continue;
        if(count==SIZE_MAX)vr_fail(4);
        count++;
    }}
    if(!count)return;
    size_t capacity=32;
    if(count>SIZE_MAX/2)vr_fail(4);
    while(capacity<count*2){if(capacity>SIZE_MAX/2)vr_fail(4);capacity*=2;}
    uint64_t small[32]={0};
    uint64_t *keys=capacity==32?small:allocate(capacity,sizeof(uint64_t));
    if(keys!=small)memset(keys,0,capacity*sizeof(uint64_t));
    (*bindings)=allocate(count,sizeof(ContextFrame));
    for(int chain=0;chain<2;chain++){
    ContextFrame *first=chain?(context_defaults?&context_defaults->frame:NULL):context_head;
    for(ContextFrame *frame=first;frame;frame=frame->previous){
        if(frame->id&CONTEXT_LOCAL)continue;
        size_t slot=(size_t)(frame->id^(frame->id>>32))&(capacity-1);
        while(keys[slot] && keys[slot]!=frame->id)slot=(slot+1)&(capacity-1);
        if(keys[slot])continue;
        keys[slot]=frame->id;
        size_t at=(*length)++;
        (*bindings)[at]=(ContextFrame){NULL,frame->id,vr_shared_clone(frame->cell)};
        if(at)(*bindings)[at-1].previous=&(*bindings)[at];
    }
    }
    if(keys!=small)free(keys);
}
static void task_capture(VTask *task){context_capture(&task->bindings,&task->count);}
typedef struct {uint64_t id;VShared *cell;} ExecutionBinding;
typedef struct {ContextFrame *previous,*frames;size_t count;} ExecutionActivation;
_Static_assert(sizeof(ExecutionBinding)==16 && _Alignof(ExecutionBinding)==8,"execution binding ABI");
_Static_assert(sizeof(ExecutionActivation)==24 && _Alignof(ExecutionActivation)==8,"execution activation ABI");
VArr *vr_execution_capture(VClone clone,VDrop drop){
    if(!clone || !drop)vr_fail(14);
    ContextFrame *frames=NULL;size_t count=0;context_capture(&frames,&count);
    VArr *result=vr_arr_new(NULL,count,sizeof(ExecutionBinding),clone,drop);
    ExecutionBinding *values=(ExecutionBinding *)result->data;
    for(size_t i=0;i<count;i++)values[i]=(ExecutionBinding){frames[i].id,frames[i].cell};
    free(frames);return result;
}
int32_t vr_execution_can_run(void){
    for(ContextFrame *frame=context_head;frame;frame=frame->previous)if(frame->id&CONTEXT_SYNC)return 0;
    return 1;
}
void vr_execution_enter(ExecutionActivation *activation,const VArr *snapshot){
    if(!activation || !snapshot || snapshot->width!=sizeof(ExecutionBinding))vr_fail(14);
    if(!vr_execution_can_run())vr_fail(18);
    activation->previous=context_head;activation->count=snapshot->len;
    activation->frames=snapshot->len?allocate(snapshot->len,sizeof(ContextFrame)):NULL;
    const ExecutionBinding *values=(const ExecutionBinding *)snapshot->data;
    for(size_t i=0;i<snapshot->len;i++){
        if(!values[i].id || (values[i].id&CONTEXT_LOCAL))vr_fail(14);
        activation->frames[i]=(ContextFrame){i+1<snapshot->len?activation->frames+i+1:NULL,values[i].id,vr_shared_clone(values[i].cell)};
    }
    context_switch(activation->frames);
}
void vr_execution_leave(ExecutionActivation *activation){
    if(!activation || context_head!=activation->frames)vr_fail(14);
    context_switch(activation->previous);
    for(size_t i=0;i<activation->count;i++)vr_shared_drop(activation->frames[i].cell);
    free(activation->frames);activation->previous=NULL;activation->frames=NULL;activation->count=0;
}

/* Synchronous continuation dispatch is iterative across event definitions.
   Queued work owns its typed payload and inherited cells, never stack frames. */
typedef VStr *(*DispatchCallback)(void *);
typedef struct DispatchJob {struct DispatchJob *next;void *work;DispatchCallback callback;ContextFrame *bindings;size_t count;} DispatchJob;
static VR_THREAD_LOCAL DispatchJob *dispatch_head,*dispatch_tail;
static VR_THREAD_LOCAL ContextFrame *dispatch_origin;
static VR_THREAD_LOCAL int dispatch_running;
static VStr *dispatch_error(const char *message){
    size_t count=strlen(message);uint16_t units[96];if(count>96)vr_fail(19);
    for(size_t i=0;i<count;i++)units[i]=(unsigned char)message[i];
    return vr_str_new(units,count);
}
static void dispatch_drop_input(const VType *type,void *work){
    if(!type || !type->drop || !work)vr_fail(19);
    ArrayWork context={0};type->drop(work,&context);vr_drop_finish(&context);
}
static void dispatch_drop_job(DispatchJob *job){
    vr_box_drop(job->work);
    for(size_t i=0;i<job->count;i++)vr_shared_drop(job->bindings[i].cell);
    free(job->bindings);free(job);
}
int32_t vr_dispatch_begin(void){
    if(dispatch_running)return 0;
    if(dispatch_head || dispatch_tail)vr_fail(19);
    dispatch_running=1;dispatch_origin=context_head;return 1;
}
VStr *vr_dispatch_push(const VType *type,void *work,DispatchCallback callback){
    if(!dispatch_running || !callback)vr_fail(19);
    if(!vr_execution_can_run()){
        dispatch_drop_input(type,work);
        return dispatch_error("cannot defer dispatch inside synchronous context");
    }
    DispatchJob *job=allocate(1,sizeof(DispatchJob));*job=(DispatchJob){0};
    job->callback=callback;job->work=vr_box_new(type);memcpy(job->work,work,type->width);
    context_capture(&job->bindings,&job->count);
    if(dispatch_tail)dispatch_tail->next=job;else dispatch_head=job;
    dispatch_tail=job;return NULL;
}
VStr *vr_dispatch_finish(const VType *type,void *work,VStr *first){
    if(!dispatch_running || context_head!=dispatch_origin)vr_fail(19);
    dispatch_drop_input(type,work);size_t count=1;
    while(dispatch_head){
        if(count++>=10000){
            if(first)vr_str_drop(first);
            first=dispatch_error("event feedback exceeds 10000 queued deliveries");
            while(dispatch_head){DispatchJob *job=dispatch_head;dispatch_head=job->next;dispatch_drop_job(job);}
            dispatch_tail=NULL;break;
        }
        DispatchJob *job=dispatch_head;dispatch_head=job->next;if(!dispatch_head)dispatch_tail=NULL;
        ContextFrame *previous=context_head;context_switch(job->count?job->bindings:NULL);
        VStr *error=job->callback(job->work);
        if(context_head!=(job->count?job->bindings:NULL))vr_fail(19);
        context_switch(previous);
        if(error){if(!first)first=error;else vr_str_drop(error);}
        dispatch_drop_job(job);
    }
    dispatch_origin=NULL;dispatch_running=0;return first;
}

static void task_enqueue(VTask *task) {
    task->next=NULL;task->state=TASK_QUEUED;
    if(task_tail)task_tail->next=task;else task_head=task;
    task_tail=task;
}
/* Task records carry heap positions, so unlink/cancellation needs no allocation. */
static VR_THREAD_LOCAL VTask **task_timers;
static VR_THREAD_LOCAL size_t task_timer_len,task_timer_capacity;
static int timer_less(VTask *a,VTask *b){return a->deadline<b->deadline || (a->deadline==b->deadline && a->id<b->id);}
static void timer_swap(size_t a,size_t b){VTask *temporary=task_timers[a];task_timers[a]=task_timers[b];task_timers[b]=temporary;task_timers[a]->timer_index=a;task_timers[b]->timer_index=b;}
static void timer_up(size_t at){while(at){size_t parent=(at-1)/2;if(!timer_less(task_timers[at],task_timers[parent]))break;timer_swap(at,parent);at=parent;}}
static void timer_down(size_t at){
    while(at<task_timer_len/2){
        size_t left=at*2+1,right=left+1,child=left;
        if(right<task_timer_len && timer_less(task_timers[right],task_timers[left]))child=right;
        if(!timer_less(task_timers[child],task_timers[at]))break;
        timer_swap(child,at);at=child;
    }
}
static void timer_remove(VTask *task){
    size_t at=task->timer_index;if(at==SIZE_MAX)return;
    if(at>=task_timer_len || task_timers[at]!=task)vr_fail(15);
    VTask *last=task_timers[--task_timer_len];task->timer_index=SIZE_MAX;
    if(at<task_timer_len){task_timers[at]=last;last->timer_index=at;if(at && timer_less(last,task_timers[(at-1)/2]))timer_up(at);else timer_down(at);}
    if(!task_timer_len){free(task_timers);task_timers=NULL;task_timer_capacity=0;}
}
static void timer_arm(VTask *task,uint64_t deadline){
    if(task->timer_index!=SIZE_MAX && task->deadline==deadline)return;
    timer_remove(task);
    if(task_timer_len==task_timer_capacity){
        if(task_timer_capacity>SIZE_MAX/2/sizeof(VTask *))vr_fail(4);
        size_t capacity=task_timer_capacity?task_timer_capacity*2:8;
        VTask **items=realloc(task_timers,capacity*sizeof(VTask *));if(!items)vr_fail(4);
        task_timers=items;task_timer_capacity=capacity;
    }
    task->deadline=deadline;task->timer_index=task_timer_len;task_timers[task_timer_len++]=task;timer_up(task->timer_index);
}
static void timer_compact(void){
    if(task_timer_capacity<=64 || task_timer_len>=task_timer_capacity/4)return;
    size_t capacity=64;while(capacity<task_timer_len)capacity*=2;
    VTask **items=realloc(task_timers,capacity*sizeof(VTask *));if(items){task_timers=items;task_timer_capacity=capacity;}
}
static void timer_ready(void){
    if(!task_timer_len)return;
    uint64_t now=vr_time_monotonic();
    while(task_timer_len && task_timers[0]->deadline<=now){
        VTask *task=task_timers[0];timer_remove(task);
        if(task->cancelled)continue;
        if(task->state==TASK_WAITING)task_enqueue(task);else if(task->state==TASK_RUNNING)task->woken=1;else if(task->state!=TASK_QUEUED)vr_fail(15);
    }
}
int32_t vr_task_deadline(uint64_t deadline){
    VTask *task=task_current;
    if(!task || task->state!=TASK_RUNNING || task->cancelled)return 1;
    if(vr_time_monotonic()>=deadline){timer_remove(task);return 1;}
    timer_arm(task,deadline);return 0;
}
int32_t vr_task_wait(void){
    if(task_running || task_current)return -1;
    for(ContextFrame *frame=context_head;frame;frame=frame->previous)if(frame->id&CONTEXT_SYNC)return -1;
    timer_ready();if(task_head)return 1;
    if(!task_timer_len)return 0;
    time_wait_until(task_timers[0]->deadline);timer_ready();return task_head!=NULL;
}

static VTask *task_find(uint64_t id) {
    if(id)for(VTask *task=task_all;task;task=task->all_next)if(task->id==id)return task;
    return NULL;
}
static void task_unqueue(VTask *task) {
    VTask *previous=NULL;
    for(VTask *at=task_head;at;previous=at,at=at->next)if(at==task){
        if(previous)previous->next=at->next;else task_head=at->next;
        if(task_tail==at)task_tail=previous;
        task->next=NULL;return;
    }
    vr_fail(15);
}
typedef struct {ContextFrame *context;VTask *task;} TaskActivation;
static TaskActivation task_before(VTask *task) {
    TaskActivation previous={context_head,task_current};
    task_current=task;context_switch(task->count?task->bindings:NULL);return previous;
}
static void task_after(VTask *task,TaskActivation previous) {
    if(task_current!=task || context_head!=(task->count?task->bindings:NULL))vr_fail(15);
    context_switch(previous.context);task_current=previous.task;
}
/* A checked immediate async closure can borrow its caller's locals. Bind
   the next step while its constructor is protected, before spawn observers.
   Several children can borrow the same parent in one select expression. */
void vr_task_borrow_capture(void) {
    if(!task_constructing || task_capture_owner || !task_current || task_current->state!=TASK_RUNNING)vr_fail(15);
    task_capture_owner=task_current;
}
static void task_cancel_queue(VTask *task) {
    task->cancel_next=NULL;
    if(task_cancel_tail)task_cancel_tail->cancel_next=task;else task_cancel_head=task;
    task_cancel_tail=task;
}
int32_t vr_task_cancel(uint64_t id);
static void task_destroy(VTask *task) {
    int resume=task->state==TASK_CAPTURE_WAIT;
    if(!resume){
        timer_remove(task);
        if(task->state==TASK_QUEUED)task_unqueue(task);
        VTask **at=&task_all;
        while(*at && *at!=task)at=&(*at)->all_next;
        if(!*at)vr_fail(15);
        *at=task->all_next;task->state=TASK_FINISHING;task->cancelled=1;
    }else if(task->captures)vr_fail(15);
    TaskActivation previous=task_before(task);
    if(!resume){
        while(task->finalizers){
            TaskFinalizer *finalizer=task->finalizers;task->finalizers=finalizer->next;
            TaskFinishCallback callback;memcpy(&callback,finalizer->callback,sizeof(callback));
            callback.code(callback.environment);vr_box_drop(finalizer->callback);free(finalizer);
        }
        if(task->captures){
            /* The operation may have been cancelled during construction,
               before an outer channel could take ownership of its inputs. */
            task_after(task,previous);
            task->state=TASK_CAPTURE_WAIT;
            vr_task_construct_enter();
            for(VTask *child=task_all;child;child=child->all_next)
                if(child->capture_owner==task && !child->cancelled)vr_task_cancel(child->id);
            vr_task_construct_leave();
            return;
        }
    }
    VTask *owner=task->capture_owner;
    vr_box_drop(task->callback);task_after(task,previous);
    for(size_t i=0;i<task->count;i++)vr_shared_drop(task->bindings[i].cell);
    free(task->bindings);free(task);
    if(owner){
        if(!owner->captures)vr_fail(15);
        if(!--owner->captures && owner->state==TASK_CAPTURE_WAIT){
            task_cancel_queue(owner);
            task_cancel_drain();
        }
    }
}
static uint64_t task_spawn(const VType *type,const void *callback,int stepping) {
    if(!type || type->width!=sizeof(TaskCallback) || !callback)vr_fail(15);
    TaskCallback function;memcpy(&function,callback,sizeof(function));
    if(!function.code)vr_fail(7);
    VTask *task=allocate(1,sizeof(VTask));
    *task=(VTask){0};task->timer_index=SIZE_MAX;task->id=vr_context_key();task->trigger=task_current?task_current->id:0;task->stepping=stepping;
    if(task_capture_owner){
        if(!stepping || task_capture_owner!=task_current || task_current->captures==SIZE_MAX)vr_fail(15);
        task->capture_owner=task_capture_owner;
        task_capture_owner=NULL;
        task_current->captures++;
    }
    task->callback=vr_box_new(type);memcpy(task->callback,callback,type->width);
    task_capture(task);task->all_next=task_all;task_all=task;task_enqueue(task);
    uint64_t id=task->id;
    if(task_observer){TaskObserverCallback observer;memcpy(&observer,task_observer,sizeof(observer));observer.code(observer.environment,id);}
    return id;
}
uint64_t vr_task_spawn(const VType *type,const void *callback){return task_spawn(type,callback,0);}
uint64_t vr_task_spawn_step(const VType *type,const void *callback){return task_spawn(type,callback,1);}
uint64_t vr_task_current(void){return task_current?task_current->id:0;}
uint64_t vr_task_trigger(void){return task_current?task_current->trigger:0;}
int32_t vr_task_ready(void){timer_ready();return task_head!=NULL;}
int32_t vr_task_pending(uint64_t id) {
    for(VTask *task=task_all;task;task=task->all_next)if(!task->cancelled && (!id || task->id==id))return 1;
    return 0;
}
int32_t vr_task_wake(uint64_t id) {
    VTask *task=task_find(id);if(!task || task->cancelled)return 0;
    timer_remove(task);
    if(task->state==TASK_WAITING)task_enqueue(task);
    else if(task->state==TASK_RUNNING)task->woken=1;
    return 1;
}
static void task_cancel_drain(void){
    if(task_constructing || task_cancelling)return;
    task_cancelling=1;
    while(task_cancel_head){
        VTask *task=task_cancel_head;task_cancel_head=task->cancel_next;if(!task_cancel_head)task_cancel_tail=NULL;
        task->cancel_next=NULL;task_destroy(task);
    }
    task_cancelling=0;
}
int32_t vr_task_cancel(uint64_t id) {
    VTask *task=task_find(id);if(!task || task->cancelled)return 0;
    if(task->state==TASK_RUNNING){timer_remove(task);task->cancelled=1;return 1;}
    task->cancelled=1;timer_remove(task);task_cancel_queue(task);task_cancel_drain();return 1;
}
uint64_t vr_task_on_finish(uint64_t id,const VType *type,void *body) {
    if(!type || type->width!=sizeof(TaskFinishCallback) || !body)vr_fail(15);
    TaskFinishCallback callback;memcpy(&callback,body,sizeof(callback));if(!callback.code)vr_fail(7);
    VTask *task=task_find(id);
    if(!task || task->cancelled){ArrayWork work={0};type->drop(body,&work);vr_drop_finish(&work);return 0;}
    TaskFinalizer *finalizer=allocate(1,sizeof(TaskFinalizer));finalizer->next=NULL;finalizer->id=vr_context_key();finalizer->callback=vr_box_new(type);
    memcpy(finalizer->callback,body,type->width);
    if(task->finalizers_tail)task->finalizers_tail->next=finalizer;else task->finalizers=finalizer;
    task->finalizers_tail=finalizer;return finalizer->id;
}
int32_t vr_task_remove_finish(uint64_t id,uint64_t registration) {
    VTask *task=task_find(id);if(!task || !registration)return 0;
    TaskFinalizer *previous=NULL;
    for(TaskFinalizer *at=task->finalizers;at;previous=at,at=at->next)if(at->id==registration){
        if(previous)previous->next=at->next;else task->finalizers=at->next;
        if(task->finalizers_tail==at)task->finalizers_tail=previous;
        vr_box_drop(at->callback);free(at);return 1;
    }
    return 0;
}
static int32_t task_run_ready_inner(int32_t limit,VTask *ui_owner) {
    timer_compact();timer_ready();
    int32_t count=0;
    while(task_head && count<limit){
        VTask *task=task_head;task_head=task->next;if(!task_head)task_tail=NULL;
        task->next=NULL;task->state=TASK_RUNNING;task->woken=0;
        TaskActivation previous=task_before(task);int32_t step;
        if(task->stepping){TaskStepCallback callback;memcpy(&callback,task->callback,sizeof(callback));step=callback.code(callback.environment);}
        else{TaskCallback callback;memcpy(&callback,task->callback,sizeof(callback));step=callback.code(callback.environment)?1:2;}
        if(step<0 || step>2)vr_fail(15);
        task_after(task,previous);count++;
        if(step==1 || task->cancelled)task_destroy(task);
        else if(step==2 || task->woken){timer_remove(task);task_enqueue(task);}
        else task->state=TASK_WAITING;
        timer_ready();
        if(ui_owner && ui_owner->cancelled)break;
    }
    return count;
}
int32_t vr_task_run(int32_t limit) {
    if(task_running || task_current || limit<0)return -1;
    for(ContextFrame *frame=context_head;frame;frame=frame->previous)if(frame->id&CONTEXT_SYNC)return -2;
    task_running=1;int32_t count=task_run_ready_inner(limit,NULL);task_running=0;return count;
}
/* The UI loop may be inside a running coroutine. Polling other tasks preserves
   that running task as the parent and never allows ordinary recursive runReady. */
static int32_t ui_task_pump(int32_t limit) {
    if(limit<0 || task_constructing || task_cancelling)return -1;
    for(ContextFrame *frame=context_head;frame;frame=frame->previous)if(frame->id&CONTEXT_SYNC)return -2;
    if(!task_running && !task_current)return vr_task_run(limit);
    if(task_running && task_current && task_current->state==TASK_RUNNING)return task_run_ready_inner(limit,task_current);
    return -1;
}
static void task_finish(void) {
    if(task_current || task_running)vr_fail(15);
    while(task_all)task_destroy(task_all);
    vr_box_drop(task_observer);task_observer=NULL;
    if(task_head || task_tail || task_timer_len || task_timers || task_cancel_head || task_cancel_tail || task_capture_owner || task_constructing || task_cancelling)vr_fail(15);
}

int32_t vr_arr_len(const VArr *a) {if(a->len>INT32_MAX) vr_fail(1);return (int32_t)a->len;}
void *vr_fixed_at(void *data,int32_t index,uint64_t length,uint64_t width){
    if(index<0 || (uint64_t)index>=length)vr_fail(3);
    if(width && (uint64_t)index>SIZE_MAX/width)vr_fail(4);
    return (unsigned char *)data+(size_t)index*(size_t)width;
}
void *vr_arr_at(VArr *a,int32_t i) {if(i<0 || (size_t)i>=a->len) vr_fail(3);return a->data+(size_t)i*a->width;}
static void array_reserve(VArr *a,size_t capacity) {
    if(capacity > INT32_MAX) vr_fail(4);
    if(capacity <= a->cap) return;
    const size_t front = array_front(a);
    const size_t total = a->cap + front;
    size_t next=total ? total : 4;
    while(next < capacity) next=next > INT32_MAX/2 ? INT32_MAX : next*2;
    if(next > SIZE_MAX/a->width) vr_fail(4);
    unsigned char *data;
    if(array_is_inline(a)) {
        if (next * a->width <= VR_ARRAY_FLOOR) {
            a->cap=next;
            return;
        }
        data=take_buffer(next * a->width);
        if(!data)data=allocate(next,a->width);
        if(a->len)memcpy(data,a->data,a->len*a->width);
    } else {
        data = a->data - front * a->width;
        if (next > total) {
            data = realloc(data, next * a->width);
            if (!data) vr_fail(4);
        }
        if (front && a->len) memmove(data, data + front * a->width, a->len * a->width);
    }
    array_set_front(a, 0);
    array_set_block_size(a, next * a->width);
    a->data=data;a->cap=next;
}
/* Array elements use ordinary eight-byte native cells. */
void vr_arr_append_all(VArr *a,VArr *insert) {
    if(a==insert || a->width!=insert->width || insert->len>INT32_MAX-a->len) vr_fail(4);
    size_t length=a->len+insert->len;
    /* The input is consumed. Move its buffer if the destination would
       otherwise have to allocate and copy all those same elements. */
    if(!a->len && insert->len>a->cap + array_front(a) && !array_is_inline(insert)) {
        array_release_data(a);
        a->data=insert->data;
        a->len=insert->len;
        a->cap=insert->cap;
        array_set_front(a, array_front(insert));
        array_set_block_size(a, array_block_size(insert));
        insert->data=NULL;
        array_release(insert);
        return;
    }
    array_reserve(a,length);
    if(insert->len) memcpy(a->data+a->len*a->width,insert->data,insert->len*a->width);
    a->len=length;
    array_release(insert);
}
void vr_arr_reserve(VArr *a,int32_t capacity) {
    if(capacity < 0) vr_fail(4);
    array_reserve(a,(size_t)capacity);
}
int32_t vr_arr_capacity(const VArr *a) { return (int32_t)(a->cap + array_front(a)); }
void vr_arr_append(VArr *a,const void *value) {
    array_reserve(a,a->len+1);
    memcpy(a->data+a->len*a->width,value,a->width);a->len++;
}
void vr_arr_push(VArr *a,const void *value) {
    array_reserve(a,a->len+1);
    if(!a->clone){memcpy(a->data+a->len*a->width,value,a->width);a->len++;return;}
    ArrayWork work={0};a->clone(a->data+a->len*a->width,value,&work);vr_clone_finish(&work);a->len++;
}
/* Recover the entire allocation when the last live element leaves. */
static void array_rewind(VArr *a) {
    size_t front = array_front(a);
    if (!front) return;
    a->data -= front * a->width;
    a->cap += front;
    array_set_front(a, 0);
}
void vr_arr_clear(VArr *a) {
    ArrayWork work={0};
    drop_array_elements(a,&work);
    vr_drop_finish(&work);a->len=0;
    array_rewind(a);
}
void vr_arr_swap(VArr *a,int32_t first,int32_t second) {
    unsigned char *left=vr_arr_at(a,first),*right=vr_arr_at(a,second);
    for(size_t i=0;i<a->width;i++) {unsigned char value=left[i];left[i]=right[i];right[i]=value;}
}
/* Keep the suffix contiguous after consuming a prefix. Inline arrays have
   at most 128 bytes, so only external buffers need a movable start. */
static void array_consume_front(VArr *a, size_t count) {
    size_t front = array_front(a);
    memset(a->data, 0, count * a->width);
    a->data += count * a->width;
    a->len -= count;
    a->cap -= count;
    array_set_front(a, front + count);
    if (!a->len) array_rewind(a);
}

/* Transfer one complete element into caller-owned, padded storage. */
void vr_arr_remove(void *output,VArr *a,int32_t index) {
    unsigned char *slot=vr_arr_at(a,index);
    memcpy(output,slot,a->width);
    if (index == 0 && !array_is_inline(a)) {
        array_consume_front(a, 1);
        return;
    }
    memmove(slot,slot+a->width,(a->len-(size_t)index-1)*a->width);
    a->len--;
    memset(a->data+a->len*a->width,0,a->width);
}
static size_t slice_index(int32_t i,size_t len);

/* Copying a range must keep the source independent, including when a row
   contains strings, arrays or nested boxes. Scalar ranges need no callback. */
static void array_extend_range(VArr *dst, const VArr *src, size_t at, size_t count) {
    if (src->width != dst->width || at > src->len || count > src->len - at ||
        count > INT32_MAX - dst->len) vr_fail(4);
    if (!count) return;
    array_reserve(dst, dst->len + count);
    unsigned char *out = dst->data + dst->len * dst->width;
    const unsigned char *in = src->data + at * src->width;
    if (!src->clone) {
        memcpy(out, in, count * src->width);
    } else {
        ArrayWork work = {0};
        for (size_t i = 0; i < count; ++i) {
            src->clone(out + i * dst->width, in + i * src->width, &work);
        }
        vr_clone_finish(&work);
    }
    dst->len += count;
}

__attribute__((visibility("hidden")))
void vr_arr_extend(VArr *dst, const VArr *src) {
    array_extend_range(dst, src, 0, src->len);
}

__attribute__((visibility("hidden")))
VArr *vr_arr_slice(const VArr *src, int32_t start, int32_t end) {
    size_t first = slice_index(start, src->len);
    size_t last = slice_index(end, src->len);
    /* The capacity of a fresh slice follows reserve(0, count), even for a
       partial final block. Keep small value slices in the array allocation
       instead of allocating a second buffer and immediately extending it. */
    if (first < last && !src->clone && !src->drop && last - first <= VR_INLINE_ARRAY_LIMIT) {
        const size_t count = last - first;
        const unsigned char *begin = src->data + first * src->width;
        if (count >= 4 && !(count & (count - 1)) && count * src->width <= VR_INLINE_ARRAY_LIMIT)
            return vr_arr_new(begin, count, src->width, NULL, NULL);
        size_t capacity = 4;
        while (capacity < count) capacity *= 2;
        if (src->width <= VR_INLINE_ARRAY_LIMIT / capacity) {
            VArr *part = vr_arr_new(NULL, capacity, src->width, NULL, NULL);
            memcpy(part->data, begin, count * src->width);
            part->len = count;
            return part;
        }
    }
    VArr *out = vr_arr_new(NULL, 0, src->width, src->clone, src->drop);
    if (first < last) array_extend_range(out, src, first, last - first);
    return out;
}

/* The caller transfers the insertion array. Removed values transfer to result;
   both directions preserve unique ownership without invoking clone callbacks. */
VArr *vr_arr_splice(VArr *a,int32_t start,int32_t count,VArr *insert) {
    if (a == insert || a->width != insert->width) vr_fail(4);
    size_t at=slice_index(start,a->len);
    size_t removed=count < 0 ? 0 : (size_t)count;
    if(removed > a->len-at) removed=a->len-at;
    if(insert->len > INT32_MAX-(a->len-removed)) vr_fail(4);
    size_t length=a->len-removed+insert->len;
    VArr *result=vr_arr_new(a->data+at*a->width,removed,a->width,a->clone,a->drop);
    if (!at && removed > insert->len && !array_is_inline(a)) {
        array_consume_front(a, removed - insert->len);
    } else if (!at && insert->len > removed) {
        size_t add = insert->len - removed;
        size_t front = array_front(a);
        if (front >= add) {
            a->data -= add * a->width;
            a->cap += add;
            array_set_front(a, front - add);
        } else {
            array_reserve(a, length);
            /* Split spare capacity between both ends to keep alternating
               inserts from shifting the entire array on each operation. */
            size_t head = array_is_inline(a) ? 0 : (a->cap - length) / 2;
            memmove(a->data + (head + insert->len) * a->width,
                    a->data + removed * a->width, (a->len - removed) * a->width);
            if (head) {
                array_set_front(a, array_front(a) + head);
                a->data += head * a->width;
                a->cap -= head;
            }
        }
    } else {
        array_reserve(a,length);
        memmove(a->data+(at+insert->len)*a->width,a->data+(at+removed)*a->width,(a->len-at-removed)*a->width);
    }
    if(insert->len) memcpy(a->data+at*a->width,insert->data,insert->len*a->width);
    array_release(insert);
    if(length < a->len) memset(a->data+length*a->width,0,(a->len-length)*a->width);
    a->len=length;return result;
}
void vr_print_int(int32_t x) { printf("%d\n",x); fflush(stdout); }
void vr_print_float(double x) { printf("%.15g\n",x); fflush(stdout); }
void vr_print_bool(int32_t x) { puts(x ? "true" : "false"); fflush(stdout); }
static void write_utf8(FILE *stream, uint32_t cp) {
    if (cp < 0x80) fputc((int)cp,stream);
    else if (cp < 0x800) { fputc(0xC0 | (cp>>6),stream); fputc(0x80 | (cp&63),stream); }
    else if (cp < 0x10000) { fputc(0xE0 | (cp>>12),stream); fputc(0x80 | ((cp>>6)&63),stream); fputc(0x80 | (cp&63),stream); }
    else { fputc(0xF0 | (cp>>18),stream); fputc(0x80 | ((cp>>12)&63),stream); fputc(0x80 | ((cp>>6)&63),stream); fputc(0x80 | (cp&63),stream); }
}
static void print_string(FILE *stream, const VStr *s) {
    for(size_t i=0;i<s->len;i++) {
        uint32_t cp=s->data[i];
        if(cp >= 0xD800 && cp<=0xDBFF && i+1<s->len && s->data[i+1]>=0xDC00 && s->data[i+1]<=0xDFFF) {
            cp=0x10000+((cp-0xD800)<<10)+(s->data[++i]-0xDC00);
        } else if(cp>=0xD800 && cp<=0xDFFF) cp=0xFFFD;
        write_utf8(stream,cp);
    }
    fputc('\n',stream); fflush(stream);
}
void vr_print_string(const VStr *s) { print_string(stdout,s); }
void vr_eprint_string(const VStr *s) { print_string(stderr,s); }
void vr_print_array(const VArr *a) { putchar('['); for(size_t i=0;i<a->len;i++) printf(i ? ", %d" : "%d",*(const int32_t *)(a->data+i*a->width)); puts("]"); fflush(stdout); }
_Noreturn void vr_panic(const VStr *s) { fputs("Teyra panic: ",stderr); print_string(stderr,s); exit(70); }

/* The checked TextBuilder stores UTF-16 units in eight-byte u16[] cells. */
#if !defined(_WIN32)
__attribute__((visibility("hidden")))
#endif
void vr_text_builder_append_range(VArr *units, const VStr *text, int32_t start, int32_t end) {
    if (start < 0 || end < start || end > vr_str_len(text)) {
        uint16_t message[] = u"text range out of bounds";
        const VStr error = {sizeof(message) / sizeof(*message) - 1, message};
        vr_panic(&error);
    }
    if (start == end) return;

    size_t count = (size_t)(end - start);
    if (units->len > INT32_MAX - count) vr_fail(1);
    size_t length = units->len + count;
    array_reserve(units, length);
    const uint16_t *source = text->data + start;
    unsigned char *destination = units->data + units->len * sizeof(uint64_t);
    for (size_t i = 0; i < count; ++i) {
        uint64_t cell = 0;
        memcpy(&cell, source + i, sizeof(*source));
        memcpy(destination + i * sizeof(cell), &cell, sizeof(cell));
    }
    units->len = length;
}

int32_t vr_float_to_int(double d) { if(!isfinite(d) || d < -2147483648.0 || d >= 2147483648.0) vr_fail(5); return (int32_t)d; }
typedef struct State { VStr *key; int32_t value; struct State *next; } State;
static State *states;
static void (*ui_runtime_cleanup)(void);
int32_t vr_state(const VStr *key,int32_t initial) {
    if(host && host->get) return host->get(key->data,key->len,initial);
    for(State *s=states;s;s=s->next) if(vr_str_eq(key,s->key)) return s->value;
    State *s=allocate(1,sizeof(State));s->key=vr_str_clone(key);s->value=initial;s->next=states;states=s;return initial;
}
void vr_set_state(const VStr *key,int32_t value) {
    if(host && host->set) {host->set(key->data,key->len,value);return;}
    for(State *s=states;s;s=s->next) if(vr_str_eq(key,s->key)) {s->value=value;return;}
    vr_state(key,value);
}
/* Managed worker transfer keeps the runtime allocation/refcount boundary as a
   typed pointer move. Teyra owns the value before take and after restore; the
   native word is never a second owner and is stored only in an atomic slot. */
uint64_t vr_text_take(VStr *value) {return (uint64_t)(uintptr_t)value;}
VStr *vr_text_restore(uint64_t word) {return (VStr *)(uintptr_t)word;}
uint64_t vr_string_array_take(VArr *value) {return (uint64_t)(uintptr_t)value;}
VArr *vr_string_array_restore(uint64_t word) {return (VArr *)(uintptr_t)word;}
/* A managed worker leaves no generation-local runtime state behind. The
   per-thread string header cache is released before the native thread exits. */
void vr_managed_thread_exit(void) {
    if(context_head || task_current || task_running || dispatch_running || dispatch_head || task_all)vr_fail(15);
    context_finish_thread();
    if(task_current || task_running || dispatch_running || dispatch_head || task_all)vr_fail(15);
    context_defaults_closing=0;
    string_header_finish();
    finish_array_cache();
}
void vr_runtime_end(void) { if(ui_runtime_cleanup){ui_runtime_cleanup();ui_runtime_cleanup=NULL;} task_finish(); if(dispatch_running || dispatch_head || dispatch_tail)vr_fail(19);context_finish(); while(states) {State *s=states;states=s->next;vr_str_drop(s->key);free(s);} string_header_finish(); finish_array_cache(); }

/* Stable out-pointer ABI: all present Result payloads occupy one 8-byte word. */
typedef struct { uint64_t tag; union { VStr *text; VArr *items; uint64_t address; int32_t integer; uint8_t boolean; double floating; } payload; } VResult;
_Static_assert(sizeof(VResult)==16,"Teyra Result ABI requires 64-bit pointers");
static VStr *ascii_string(const char *text) {
    size_t len=strlen(text);uint16_t small[64];
    uint16_t *units=len<=64?small:allocate(len,sizeof(uint16_t));
    for(size_t i=0;i<len;i++) units[i]=(unsigned char)text[i];
    VStr *s=vr_str_new(units,len);if(units!=small)free(units);return s;
}
/* A move transfers ownership. It must never clone or drop a row, including
   when the row is wider than the bounded scratch space. */
__attribute__((visibility("hidden")))
void vr_arr_move(VArr *a, int32_t from, int32_t to) {
    if (from < 0 || to < 0 || (size_t)from >= a->len || (size_t)to >= a->len)
        vr_panic(ascii_string("array move index out of bounds"));
    if (from == to) return;
    unsigned char scratch[128];
    if (a->width > sizeof(scratch)) {
        int step = from < to ? 1 : -1;
        while (from != to) {
            vr_arr_swap(a, from, from + step);
            from += step;
        }
        return;
    }
    size_t width = a->width;
    unsigned char *src = a->data + (size_t)from * width;
    unsigned char *dst = a->data + (size_t)to * width;
    memcpy(scratch, src, width);
    if (from < to) memmove(src, src + width, (size_t)(to - from) * width);
    else memmove(dst + width, dst, (size_t)(from - to) * width);
    memcpy(dst, scratch, width);
}

static void result_error(VResult *out,const char *message) {memset(out,0,sizeof(*out));out->payload.text=ascii_string(message);}
/* Numeric conversion uses an explicit C locale, without changing the process
   locale. POSIX uselocale is thread-local and restored before returning. */
static int numeric_rounding_enter(int *previous) {
    *previous=fegetround();
    if(*previous==-1)return 0;
    if(*previous==FE_TONEAREST)return 1;
    if(fesetround(FE_TONEAREST)==0)return 1;
    if(fesetround(*previous)!=0)vr_fail(19);
    return 0;
}
static void numeric_rounding_leave(int previous) {
    if(previous!=FE_TONEAREST && fesetround(previous)!=0)vr_fail(19);
}
#ifdef _WIN32
typedef struct { _locale_t locale; int rounding; } VNumericLocale;
static int numeric_locale_enter(VNumericLocale *state) {
    state->locale=_create_locale(LC_NUMERIC,"C");
    if(!state->locale)return 0;
    if(!numeric_rounding_enter(&state->rounding)){_free_locale(state->locale);return 0;}
    return 1;
}
static void numeric_locale_leave(VNumericLocale *state) {numeric_rounding_leave(state->rounding);_free_locale(state->locale);}
static double numeric_parse(const char *text,char **end,const VNumericLocale *state) {return _strtod_l(text,end,state->locale);}
static int numeric_format(char *text,size_t capacity,double value,const VNumericLocale *state) {return _snprintf_l(text,capacity,"%.17g",state->locale,value);}
#else
typedef struct { locale_t locale; locale_t previous; int rounding; } VNumericLocale;
static int numeric_locale_enter(VNumericLocale *state) {
    state->locale=newlocale(LC_NUMERIC_MASK,"C",(locale_t)0);
    if(!state->locale)return 0;
    state->previous=uselocale(state->locale);
    if(!state->previous){freelocale(state->locale);return 0;}
    if(!numeric_rounding_enter(&state->rounding)){
        if(!uselocale(state->previous))vr_fail(19);
        freelocale(state->locale);return 0;
    }
    return 1;
}
static void numeric_locale_leave(VNumericLocale *state) {
    numeric_rounding_leave(state->rounding);
    if(!uselocale(state->previous))vr_fail(19);
    freelocale(state->locale);
}
static double numeric_parse(const char *text,char **end,const VNumericLocale *state) {(void)state;return strtod(text,end);}
static int numeric_format(char *text,size_t capacity,double value,const VNumericLocale *state) {(void)state;return snprintf(text,capacity,"%.17g",value);}
#endif
void vr_json_parse_float(VResult *out,const VStr *value) {
    if(value->len==SIZE_MAX){result_error(out,"number is too long");return;}
    char *text=allocate(value->len+1,1);
    for(size_t i=0;i<value->len;i++){
        if(value->data[i]==0 || value->data[i]>127){free(text);result_error(out,"invalid JSON number");return;}
        text[i]=(char)value->data[i];
    }
    text[value->len]=0;
    VNumericLocale locale;
    if(!numeric_locale_enter(&locale)){free(text);result_error(out,"numeric conversion environment unavailable");return;}
    char *end=NULL;double parsed=numeric_parse(text,&end,&locale);
    numeric_locale_leave(&locale);
    int valid=end!=text && end==text+value->len && isfinite(parsed);
    free(text);
    if(!valid){result_error(out,"JSON number cannot be represented as a finite float");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.floating=parsed;
}
void vr_json_float_text(VResult *out,double value) {
    if(!isfinite(value)){result_error(out,"non-finite float is not a JSON number");return;}
    VNumericLocale locale;
    if(!numeric_locale_enter(&locale)){result_error(out,"numeric conversion environment unavailable");return;}
    char text[64];int count=numeric_format(text,sizeof(text),value,&locale);
    numeric_locale_leave(&locale);
    if(count<0 || (size_t)count>=sizeof(text)){result_error(out,"float formatting failed");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.text=ascii_string(text);
}
void vr_code_unit(VResult *out,const VStr *s,int32_t index) {
    memset(out,0,sizeof(*out));
    if(index<0 || (size_t)index>=s->len) {result_error(out,"code unit index out of bounds");return;}
    out->tag=1;out->payload.integer=s->data[index];
}
static size_t slice_index(int32_t i,size_t len) {
    if(i>=0) return (size_t)i<len?(size_t)i:len;
    size_t magnitude=(size_t)(-(int64_t)i);return magnitude>len?0:len-magnitude;
}
VStr *vr_int_string(int32_t value) {
    uint16_t units[11];size_t at=11;uint32_t magnitude=value<0?0u-(uint32_t)value:(uint32_t)value;
    do {units[--at]=(uint16_t)('0'+magnitude%10);magnitude/=10;} while(magnitude);
    if(value<0)units[--at]='-';
    return vr_str_new(units+at,11-at);
}
/* Bytewise magnitude conversion also covers 128-bit integers on MSVC targets
   without depending on a C __int128 type or a nonportable printf extension. */
static void integer_text(char text[41],const void *value,int32_t bits,int32_t is_signed) {
    if((bits!=8 && bits!=16 && bits!=32 && bits!=64 && bits!=128) || (is_signed!=0 && is_signed!=1))vr_fail(5);
    size_t width=(size_t)bits/8;unsigned char magnitude[16]={0};
    const unsigned char *bytes=value;
    const uint16_t endian=1;int little=*(const unsigned char *)&endian;
    for(size_t i=0;i<width;i++)magnitude[i]=bytes[little?i:width-1-i];
    int negative=is_signed && (magnitude[width-1]&128);
    if(negative){unsigned carry=1;for(size_t i=0;i<width;i++){unsigned next=(unsigned)(magnitude[i]^255)+carry;magnitude[i]=(unsigned char)next;carry=next>>8;}}
    char reverse[39];size_t length=0;
    for(;;){unsigned remainder=0,nonzero=0;for(size_t i=width;i>0;i--){unsigned part=remainder*256+magnitude[i-1];magnitude[i-1]=(unsigned char)(part/10);remainder=part%10;nonzero|=magnitude[i-1];}reverse[length++]=(char)('0'+remainder);if(!nonzero)break;}
    size_t start=0;if(negative)text[start++]='-';for(size_t i=0;i<length;i++)text[start+i]=reverse[length-1-i];text[start+length]=0;
}
void vr_print_integer(const void *value,int32_t bits,int32_t is_signed){char text[41];integer_text(text,value,bits,is_signed);puts(text);fflush(stdout);}
VStr *vr_integer_string(const void *value,int32_t bits,int32_t is_signed){char text[41];integer_text(text,value,bits,is_signed);return ascii_string(text);}
static void float32_text(char text[64],double value) {
    float original=(float)value;uint32_t wanted;memcpy(&wanted,&original,sizeof(wanted));
    for(int precision=1;precision<=9;precision++) {
        snprintf(text,64,"%.*g",precision,(double)original);
        float parsed=strtof(text,NULL);uint32_t actual;memcpy(&actual,&parsed,sizeof(actual));
        if(actual==wanted)break;
    }
}
void vr_print_float32(double value){char text[64];float32_text(text,value);puts(text);fflush(stdout);}
VStr *vr_float32_string(double value){char text[64];float32_text(text,value);return ascii_string(text);}
VStr *vr_float_string(double value) {char text[64];snprintf(text,sizeof(text),"%.17g",value);return ascii_string(text);}
VStr *vr_bool_string(int32_t value) {return ascii_string(value?"true":"false");}

/* A bad prefix consumes only the bytes already accepted. This is important in
   lossy mode: the byte that breaks a sequence must be considered again. */
static uint32_t read_utf8_scalar(const unsigned char *src, size_t len, size_t stride, size_t *pos) {
    uint32_t lead = src[(*pos)++ * stride], scalar;
    unsigned left, lo = 0x80, hi = 0xbf;
    if (lead < 0x80) return lead;
    if (lead >= 0xc2 && lead <= 0xdf) {
        left = 1; scalar = lead & 31;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        left = 2; scalar = lead & 15;
        if (lead == 0xe0) lo = 0xa0;
        if (lead == 0xed) hi = 0x9f;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        left = 3; scalar = lead & 7;
        if (lead == 0xf0) lo = 0x90;
        if (lead == 0xf4) hi = 0x8f;
    } else return UINT32_MAX;
    while (left--) {
        if (*pos == len) return UINT32_MAX;
        unsigned next = src[*pos * stride];
        if (next < lo || next > hi) return UINT32_MAX;
        ++*pos;
        scalar = (scalar << 6) | (next & 63);
        lo = 0x80; hi = 0xbf;
    }
    return scalar;
}

/* The only byte belonging to a u8 value is at the start of its cell.
   Never assume the remaining padding is initialized, even for ASCII. */
static size_t decode_utf8_into(uint16_t *out, const unsigned char *src, size_t len,
                               size_t stride, int lossy) {
    size_t i = 0, n = 0;
    while (i < len) {
        const unsigned char *p = src + i * stride;
        unsigned first = p[0];
        if (first < 128) {
            if (len - i >= 4 && (p[stride] | p[2 * stride] | p[3 * stride]) < 128) {
                if (out) {
                    out[n] = (uint16_t)first;
                    out[n + 1] = p[stride];
                    out[n + 2] = p[2 * stride];
                    out[n + 3] = p[3 * stride];
                }
                i += 4;
                n += 4;
            } else {
                if (out) out[n] = (uint16_t)first;
                ++i;
                ++n;
            }
            continue;
        }
        if (first - 0xc2u <= 0x1du && len - i >= 2 && (p[stride] & 0xc0) == 0x80) {
            if (out) out[n] = (uint16_t)(((first & 31) << 6) | (p[stride] & 63));
            ++n;
            i += 2;
            continue;
        }
        if (first - 0xf0u <= 4 && len - i >= 4) {
            unsigned b = p[stride], c = p[2 * stride], d = p[3 * stride];
            unsigned lead = (first << 8) | b;
            if (lead >= 0xf090 && lead <= 0xf48f && (b & 0xc0) == 0x80
                && (c & 0xc0) == 0x80 && (d & 0xc0) == 0x80) {
                if (out) {
                    unsigned cp = (((first & 7) << 18) | ((b & 63) << 12) | ((c & 63) << 6) | (d & 63)) - 0x10000;
                    out[n] = (uint16_t)(0xd800 + (cp >> 10));
                    out[n + 1] = (uint16_t)(0xdc00 + (cp & 1023));
                }
                i += 4;
                n += 2;
                continue;
            }
        }
        uint32_t cp = read_utf8_scalar(src, len, stride, &i);
        if (cp == UINT32_MAX) {
            if (!lossy) return SIZE_MAX;
            cp = 0xfffd;
        }
        if (cp < 0x10000) {
            if (out) out[n] = (uint16_t)cp;
            ++n;
        } else {
            cp -= 0x10000;
            if (out) {
                out[n] = (uint16_t)(0xd800 + (cp >> 10));
                out[n + 1] = (uint16_t)(0xdc00 + (cp & 1023));
            }
            n += 2;
        }
    }
    return n;
}

static VStr *decode_utf8_mode(const unsigned char *src, size_t len, size_t stride, int lossy) {
    /* One input byte contributes at most one UTF-16 unit. Fill the private
       payload in place; the header publishes only the initialized prefix. */
    VStr *text = str_new_with_length(len);
    size_t n = stride == sizeof(uint64_t)
        ? decode_utf8_into(text->data, src, len, sizeof(uint64_t), lossy)
        : decode_utf8_into(text->data, src, len, stride, lossy);
    if (n == SIZE_MAX) {
        vr_str_drop(text);
        return NULL;
    }
    /* The published length can be smaller than the allocated bound. */
    if(n!=len)str_ranges_reset(text->data,n);
    text->len = n;
    return text;
}

static VStr *decode_utf8_strided(const unsigned char *bytes, size_t len, size_t stride) {
    return decode_utf8_mode(bytes, len, stride, 0);
}
static VStr *decode_utf8(const unsigned char *bytes, size_t len) {
    return decode_utf8_strided(bytes, len, 1);
}

__attribute__((visibility("hidden")))
VStr *vr_text_from_utf8_lossy(const VArr *bytes) {
    return decode_utf8_mode(bytes->data, bytes->len, bytes->width, 1);
}

__attribute__((visibility("hidden")))
int32_t vr_text_is_valid_utf8(const VArr *bytes) {
    size_t n = bytes->width == sizeof(uint64_t)
        ? decode_utf8_into(NULL, bytes->data, bytes->len, sizeof(uint64_t), 0)
        : decode_utf8_into(NULL, bytes->data, bytes->len, bytes->width, 0);
    return n != SIZE_MAX;
}
static unsigned char *encode_utf8(const VStr *s,size_t *len) {
    if(s->len>(SIZE_MAX-1)/3) vr_fail(4);
    unsigned char *bytes=allocate(s->len*3+1,1);size_t n=0;
    for(size_t i=0;i<s->len;i++) {
        uint32_t cp=s->data[i];
        if(cp>=0xD800 && cp<=0xDBFF && i+1<s->len && s->data[i+1]>=0xDC00 && s->data[i+1]<=0xDFFF){cp=0x10000+((cp-0xD800)<<10)+(s->data[++i]-0xDC00);}
        else if(cp>=0xD800 && cp<=0xDFFF){free(bytes);return NULL;}
        if(cp<0x80) bytes[n++]=(unsigned char)cp;
        else if(cp<0x800){bytes[n++]=(unsigned char)(0xC0|(cp>>6));bytes[n++]=(unsigned char)(0x80|(cp&63));}
        else if(cp<0x10000){bytes[n++]=(unsigned char)(0xE0|(cp>>12));bytes[n++]=(unsigned char)(0x80|((cp>>6)&63));bytes[n++]=(unsigned char)(0x80|(cp&63));}
        else {bytes[n++]=(unsigned char)(0xF0|(cp>>18));bytes[n++]=(unsigned char)(0x80|((cp>>12)&63));bytes[n++]=(unsigned char)(0x80|((cp>>6)&63));bytes[n++]=(unsigned char)(0x80|(cp&63));}
    }
    bytes[n]=0;*len=n;return bytes;
}

/* Count in native words without reading past the end of a non-terminated
   string. The byte mask is invariant under swapping the order of u16 lanes. */
static size_t ascii_units(const uint16_t *units, size_t len) {
    size_t n = 0;
    while (len - n >= 16) {
        uint64_t a, b, c, d;
        memcpy(&a, units + n, 8);
        memcpy(&b, units + n + 4, 8);
        memcpy(&c, units + n + 8, 8);
        memcpy(&d, units + n + 12, 8);
        if ((a | b | c | d) & UINT64_C(0xff80ff80ff80ff80)) break;
        n += 16;
    }
    while (n < len && units[n] < 0x80) ++n;
    return n;
}

static uint32_t read_utf16_scalar(const VStr *s, size_t *pos) {
    uint32_t cp = s->data[(*pos)++];
    if (cp < 0xd800 || cp > 0xdfff) return cp;
    if (cp > 0xdbff || *pos == s->len) return UINT32_MAX;
    uint32_t low = s->data[*pos];
    if (low < 0xdc00 || low > 0xdfff) return UINT32_MAX;
    ++*pos;
    return 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
}

/* String-backed std/bytes.byteAt looks up a byte without constructing an
   encoded buffer. Each UTF-16 unit costs 1..3 bytes. A valid surrogate
   pair costs four instead of six. Consume a pair crossing a block boundary
   together so a block always starts at a scalar boundary. */
__attribute__((visibility("hidden")))
int32_t vr_text_utf8_byte(const VStr *s, int32_t index) {
    if (index < 0 || (size_t)index / 3 >= s->len) return -1;
    size_t i = 0, skip = (size_t)index;
    while (skip >= 48 && s->len - i >= 17) {
        const uint16_t *p = s->data + i;
        unsigned extra = 0, pairs = 0;
        for (size_t j = 0; j < 16; ++j) {
            unsigned u = p[j];
            extra += (u >= 0x80) + (u >= 0x800);
            pairs += (u >> 10 == 0x36) & (p[j+1] >> 10 == 0x37);
        }
        unsigned carry = (p[15] >> 10 == 0x36) & (p[16] >> 10 == 0x37);
        size_t width = 16 + extra - pairs * 2 + carry * 3;
        if (skip < width) break;
        skip -= width;
        i += 16 + carry;
    }
    while (i < s->len) {
        uint32_t cp = read_utf16_scalar(s, &i);
        if (cp == UINT32_MAX) cp = 0xfffd;
        unsigned width = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (skip < width) {
            if (width == 1) return (int32_t)cp;
            unsigned bits = cp >> (6 * (width - 1 - (unsigned)skip));
            if (skip) return (int32_t)(0x80 | (bits & 63));
            return (int32_t)((256u - (256u >> width)) | bits);
        }
        skip -= width;
    }
    return -1;
}

/* Negative codes distinguish the two observable failures of utf8Length.
   Always stop at the first failure, in the same order as std/text. */
static int32_t utf8_cell_count(const VStr *s, int lossy) {
    size_t count = 0, i = 0;
    while (i < s->len) {
        if (s->data[i] < 0x80) {
            size_t run = ascii_units(s->data + i, s->len - i);
            if (run > INT32_MAX - count) return -2;
            count += run;
            i += run;
            if (i == s->len) break;
        }
        /* A block without surrogates needs one, two or three bytes per
           unit. Let the host vectorize this fixed-size reduction. */
        while (s->len - i >= 16 && count <= INT32_MAX - 48) {
            if ((unsigned)s->data[i] - 0xd800u < 0x800u) {
                unsigned mismatch = 0;
                for (size_t j = 0; j < 16; j += 2) {
                    mismatch |= (s->data[i + j] ^ 0xd800u) | (s->data[i + j + 1] ^ 0xdc00u);
                }
                if (mismatch >= 0x400u) break;
                i += 16;
                count += 32;
                continue;
            }
            unsigned bad = 0, extra = 0;
            for (size_t j = 0; j < 16; ++j) {
                unsigned u = s->data[i + j];
                bad |= u - 0xd800u < 0x800u;
                extra += (u >= 0x80) + (u >= 0x800);
            }
            if (bad) break;
            i += 16;
            count += 16 + extra;
        }
        if (i == s->len) break;
        /* On mixed blocks scan each scalar only once. */
        size_t stop = s->len - i < 16 ? s->len : i + 16;
        do {
            uint32_t cp = read_utf16_scalar(s, &i);
            if (cp == UINT32_MAX) {
                if (!lossy) return -1;
                cp = 0xfffd;
            }
            count += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            if (count > INT32_MAX) return -2;
        } while (i < stop);
    }
    return (int32_t)count;
}

__attribute__((visibility("hidden")))
void vr_text_utf8_length(VResult *out, const VStr *text) {
    int32_t n = utf8_cell_count(text, 0);
    if (n == -1) result_error(out, "unpaired UTF-16 surrogate");
    else if (n < 0) result_error(out, "UTF-8 byte count exceeds int");
    else *out = (VResult){.tag = 1, .payload.integer = n};
}

static inline void utf8_cell(unsigned char *dest, size_t i, unsigned char byte) {
    uint64_t cell = 0;
    memcpy(&cell, &byte, 1);
    memcpy(dest + i * sizeof(cell), &cell, sizeof(cell));
}

/* A typed u8 array has a full native cell for each byte. Reserve the exact
   length, then write into that storage without allocating a packed copy. */
static VArr *utf8_cells(const VStr *s, int lossy) {
    int32_t length = utf8_cell_count(s, lossy);
    if (length == -1) return NULL;
    if (length < 0) vr_fail(4);
    VArr *out = vr_arr_new(NULL, (size_t)length, sizeof(uint64_t), NULL, NULL);
    unsigned char *dest = out->data;
    if ((size_t)length == s->len) {
        for (size_t i = 0; i < s->len; ++i) utf8_cell(dest, i, (unsigned char)s->data[i]);
        return out;
    }
    size_t i = 0, n = 0;
    while (i < s->len) {
        uint32_t cp = read_utf16_scalar(s, &i);
        if (cp == UINT32_MAX) cp = 0xfffd;
        if (cp < 0x80) {
            utf8_cell(dest, n++, (unsigned char)cp);
            continue;
        }
        if (cp < 0x800) {
            utf8_cell(dest, n++, (unsigned char)(0xc0 | (cp >> 6)));
        } else {
            if (cp < 0x10000) {
                utf8_cell(dest, n++, (unsigned char)(0xe0 | (cp >> 12)));
            } else {
                utf8_cell(dest, n++, (unsigned char)(0xf0 | (cp >> 18)));
                utf8_cell(dest, n++, (unsigned char)(0x80 | ((cp >> 12) & 63)));
            }
            utf8_cell(dest, n++, (unsigned char)(0x80 | ((cp >> 6) & 63)));
        }
        utf8_cell(dest, n++, (unsigned char)(0x80 | (cp & 63)));
    }
    return out;
}

__attribute__((visibility("hidden")))
VArr *vr_text_utf8_lossy(const VStr *text) {
    return utf8_cells(text, 1);
}

void vr_text_utf8(VResult *out, const VStr *text) {
    VArr *bytes = utf8_cells(text, 0);
    if (!bytes) result_error(out, "unpaired UTF-16 surrogate");
    else *out = (VResult){.tag = 1, .payload.items = bytes};
}

/* C strings own packed UTF-8 storage. They can use the encoder's allocation
   directly, with the same validation as std/ffi.utf8. */
__attribute__((visibility("hidden")))
void vr_text_c_utf8(VResult *out, const VStr *text) {
    size_t length;
    unsigned char *encoded = encode_utf8(text, &length);
    if (!encoded) {
        result_error(out, "unpaired UTF-16 surrogate");
        return;
    }
    if (length > INT32_MAX) {
        free(encoded);
        vr_fail(4);
    }
    if (memchr(encoded, 0, length)) {
        free(encoded);
        result_error(out, "C strings cannot contain NUL");
        return;
    }
    *out = (VResult){.tag = 1, .payload.address = (uint64_t)(uintptr_t)encoded};
}

/* Foreign strings promise readable bytes only up to the first NUL or
   the bound. Locate it before decoding so an unterminated invalid input
   reports the same error as the checked std/ffi implementation. */
__attribute__((visibility("hidden")))
void vr_ffi_read_utf8(VResult *out, uint64_t address, int32_t limit) {
    if (!address) { result_error(out, "null C string"); return; }
    if (limit < 0) { result_error(out, "negative C string byte limit"); return; }
    const unsigned char *data = (const unsigned char *)(uintptr_t)address;
    int32_t length = 0;
    while (length < limit && data[length] != 0) length++;
    if (length == limit) { result_error(out, "C string has no NUL within byte limit"); return; }
    VStr *text = decode_utf8(data, (size_t)length);
    if (!text) { result_error(out, "invalid UTF-8 byte sequence"); return; }
    *out = (VResult){.tag = 1, .payload.text = text};
}

/* Hosted u8 arrays have one native cell per element. A foreign byte
   buffer is packed. Conversion never aliases the input or adopts its owner. */
__attribute__((visibility("hidden")))
void vr_ffi_read_bytes(VResult *out, uint64_t address, int32_t length) {
    if (length < 0) { result_error(out, "negative byte count"); return; }
    if (!address && length) { result_error(out, "null pointer"); return; }
    const uint8_t *source = (const uint8_t *)(uintptr_t)address;
    VArr *values = vr_arr_new(NULL, (size_t)length, sizeof(uint64_t), NULL, NULL);
    for (int32_t i = 0; i < length; ++i) {
        uint64_t cell = 0;
        memcpy(&cell, source + i, 1);
        memcpy(values->data + (size_t)i * sizeof(cell), &cell, sizeof(cell));
    }
    *out = (VResult){.tag = 1, .payload.items = values};
}

__attribute__((visibility("hidden")))
void vr_ffi_pack_bytes(uint64_t *out, const VArr *values) {
    if (values->width != sizeof(uint64_t) || values->len > INT32_MAX) vr_fail(4);
    uint8_t *packed = allocate(values->len + 1, 1);
    for (size_t i = 0; i < values->len; ++i)
        packed[i] = values->data[i * sizeof(uint64_t)];
    packed[values->len] = 0;
    *out = (uint64_t)(uintptr_t)packed;
}

void vr_text_from_utf8(VResult *out, const VArr *bytes) {
    VStr *text = decode_utf8_strided(bytes->data, bytes->len, bytes->width);
    if (!text) {
        result_error(out, "invalid UTF-8 byte sequence");
        return;
    }
    *out = (VResult){.tag = 1, .payload.text = text};
}

static void file_byte_copy(void *dst,const void *src,void *context) {
    (void)context;memcpy(dst,src,sizeof(uint8_t));
}
static void file_byte_drop(void *slot,void *context) {(void)slot;(void)context;}
