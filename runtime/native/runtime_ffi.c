/* Foreign addresses are never dereferenced by safe Veyra code. */
#ifndef _WIN32
#include <sched.h>
#ifdef __APPLE__
#include <pthread.h>
#else
#include <sys/syscall.h>
#endif
#endif
static atomic_flag ffi_gate=ATOMIC_FLAG_INIT;
static atomic_uintptr_t ffi_owner=ATOMIC_VAR_INIT(0);
static size_t ffi_depth;
static uintptr_t ffi_thread_id(void) {
#ifdef _WIN32
    return (uintptr_t)GetCurrentThreadId();
#elif defined(__APPLE__)
    return (uintptr_t)pthread_self();
#else
    return (uintptr_t)syscall(SYS_gettid);
#endif
}
void vr_ffi_enter(void) {
    uintptr_t id=ffi_thread_id();
    if(atomic_load_explicit(&ffi_owner,memory_order_acquire)==id){ffi_depth++;return;}
    while(atomic_flag_test_and_set_explicit(&ffi_gate,memory_order_acquire)){
#ifdef _WIN32
        SwitchToThread();
#else
        sched_yield();
#endif
    }
    ffi_depth=1;atomic_store_explicit(&ffi_owner,id,memory_order_release);
}
void vr_ffi_leave(void) {
    if(atomic_load_explicit(&ffi_owner,memory_order_relaxed)!=ffi_thread_id()||!ffi_depth)vr_fail(5);
    if(--ffi_depth)return;
    atomic_store_explicit(&ffi_owner,0,memory_order_release);
    atomic_flag_clear_explicit(&ffi_gate,memory_order_release);
}
uint64_t vr_ffi_bytes(const VArr *values) {
    if(!values||values->width!=8||values->len>INT32_MAX)vr_fail(5);
    unsigned char *bytes=malloc((size_t)values->len+1);if(!bytes)vr_fail(1);
    for(size_t i=0;i<values->len;i++)bytes[i]=(unsigned char)values->data[i*values->width];
    bytes[values->len]=0;return (uint64_t)(uintptr_t)bytes;
}
void vr_ffi_read(VResult *out,uint64_t address,int32_t max_bytes) {
    if(!address){result_error(out,"null C string");return;}
    if(max_bytes<0){result_error(out,"negative C string byte limit");return;}
    const unsigned char *bytes=(const unsigned char *)(uintptr_t)address;
    size_t n=0;while(n<(size_t)max_bytes&&bytes[n])n++;
    if(n==(size_t)max_bytes){result_error(out,"C string has no NUL within byte limit");return;}
    VArr *values=vr_arr_new(NULL,0,8,file_byte_copy,file_byte_drop);array_reserve(values,n);
    for(size_t i=0;i<n;i++)values->data[i*values->width]=bytes[i];values->len=n;
    memset(out,0,sizeof(*out));out->tag=1;out->payload.items=values;
}
void vr_ffi_free(uint64_t address) {free((void *)(uintptr_t)address);}
