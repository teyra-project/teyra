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
_Static_assert(sizeof(float)==4 && sizeof(double)==8 && FLT_RADIX==2 && FLT_MANT_DIG==24 && DBL_MANT_DIG==53,"Veyra requires IEEE binary32/binary64");
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
#else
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
#else
extern char **environ;
#endif
#endif

#ifndef _WIN32
/* realpath(path, NULL) allocates inside libc; release it with libc's free,
   independently of the runtime allocator used by allocation instrumentation. */
static void vr_free_external(void *allocation) { free(allocation); }
#endif

typedef struct { size_t len; uint16_t *data; } VStr;
/* The payload caches a seed-independent fingerprint of long contents; zero
   means unknown. Writes reset it before the unique payload changes. */
typedef struct { _Atomic size_t references; _Atomic uint64_t fingerprint; } VStrPayload;
typedef void (*VClone)(void *, const void *, void *);
typedef void (*VDrop)(void *, void *);
/* Null clone and drop callbacks mark elements copied bitwise without cleanup. */
typedef struct { size_t len; union { size_t cap; uintptr_t drop_next; }; size_t width; unsigned char *data; VClone clone; VDrop drop; } VArr;
_Noreturn void vr_fail(int32_t code);
enum { VR_INLINE_ARRAY_LIMIT = 128 };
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
static void array_release_data(VArr *a) {
    if(!array_is_inline(a))free(a->data);
}
static void array_release(VArr *a) {
    if(!a)return;
    array_release_data(a);
    free(a);
}
typedef struct {
    int32_t (*get)(const uint16_t *, size_t, int32_t);
    void (*set)(const uint16_t *, size_t, int32_t);
} VHost;
static const VHost *host;
void vr_set_host(const VHost *api) { host = api; }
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
    }
    fprintf(stderr, "Veyra runtime error: %s\n", message);
    fflush(NULL);
    exit(70);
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
static uint16_t *str_payload_new(size_t length) {
    size_t units=length?length:1;
    if(units>(SIZE_MAX-sizeof(VStrPayload))/sizeof(uint16_t))vr_fail(4);
    VStrPayload *payload=allocate(1,sizeof(VStrPayload)+units*sizeof(uint16_t));
    atomic_init(&payload->references,1);atomic_init(&payload->fingerprint,0);
    return (uint16_t *)(payload+1);
}
static int str_payload_try_retain(const uint16_t *data) {
    VStrPayload *payload=str_payload(data);
    size_t references=atomic_load_explicit(&payload->references,memory_order_relaxed);
    for(;;) {
        if(!references)vr_fail(12);
        if(references==SIZE_MAX)return 0;
        if(atomic_compare_exchange_weak_explicit(&payload->references,&references,references+1,
                memory_order_relaxed,memory_order_relaxed))return 1;
    }
}
static void str_payload_release(const uint16_t *data) {
    VStrPayload *payload=str_payload(data);
    size_t references=atomic_fetch_sub_explicit(&payload->references,1,memory_order_acq_rel);
    if(!references)vr_fail(12);
    if(references==1)free(payload);
}
static void str_ensure_unique(VStr *value) {
    VStrPayload *payload=str_payload(value->data);
    if(atomic_load_explicit(&payload->references,memory_order_acquire)==1)return;
    uint16_t *copy=str_payload_new(value->len);
    if(value->len)memcpy(copy,value->data,value->len*sizeof(uint16_t));
    str_payload_release(value->data);
    value->data=copy;
}
/* String copies reuse header blocks from a bounded per-thread list; the
   runtime end releases it. Dev modules stay synchronous and avoid native TLS,
   as for the context head below. */
#ifdef VEYRA_DEV_MODULE
#define VR_STRING_LOCAL
#else
#define VR_STRING_LOCAL _Thread_local
#endif
#define STRING_HEADER_CACHE 64
static VR_STRING_LOCAL VStr *string_header_free;
static VR_STRING_LOCAL unsigned string_header_count;
static VStr *string_header_new(void) {
    VStr *header=string_header_free;
    if(header){string_header_free=(VStr *)(void *)header->data;string_header_count--;return header;}
    return allocate(1,sizeof(VStr));
}
static void string_header_release(VStr *header) {
    if(string_header_count<STRING_HEADER_CACHE){header->len=0;header->data=(uint16_t *)(void *)string_header_free;string_header_free=header;string_header_count++;return;}
    free(header);
}
static void string_header_finish(void) {
    while(string_header_free){VStr *header=string_header_free;string_header_free=(VStr *)(void *)header->data;free(header);}
    string_header_count=0;
}
static VStr *str_new_with_length(size_t length) {
    VStr *value=string_header_new();
    value->len=length;value->data=str_payload_new(length);
    return value;
}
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
/* Long string keys hash a cached 64-bit fingerprint of their contents with
   the map's own seed. The fingerprint key is secret and fixed for the process
   lineage, so payloads inherited across fork keep valid cached values. */
static _Atomic int hash_fingerprint_state; /* 0 empty, 1 filling, 2 ready */
static uint64_t hash_fingerprint_key[2];
static void hash_fingerprint_ready(void) {
    for(;;){
        int state=atomic_load_explicit(&hash_fingerprint_state,memory_order_acquire);
        if(state==2)return;
        if(state==0 && atomic_compare_exchange_weak_explicit(&hash_fingerprint_state,&state,1,memory_order_acquire,memory_order_relaxed)){
            unsigned char bytes[16];hash_system_seed(bytes);
            memcpy(&hash_fingerprint_key[0],bytes,8);memcpy(&hash_fingerprint_key[1],bytes+8,8);
            atomic_store_explicit(&hash_fingerprint_state,2,memory_order_release);return;
        }
    }
}
static uint64_t str_fingerprint(const VStr *s) {
    VStrPayload *payload=str_payload(s->data);
    uint64_t cached=atomic_load_explicit(&payload->fingerprint,memory_order_relaxed);
    if(cached)return cached;
    hash_fingerprint_ready();
    uint64_t print=sip24((HashInput){(const unsigned char *)s->data,1,1,0,s->len*2},hash_fingerprint_key[0],hash_fingerprint_key[1]);
    if(!print)print=1;
    atomic_store_explicit(&payload->fingerprint,print,memory_order_relaxed);
    return print;
}
enum { HASH_RAW=0,HASH_F32=1,HASH_F64=2,HASH_STRING=3,HASH_BOOL=4,HASH_NULL=5,HASH_HANDLE=6 };
#define HASH_STRING_DIRECT_UNITS 16
int32_t vr_str_eq(const VStr *a, const VStr *b);
static int hash_big_endian(void){const uint16_t one=1;return *(const unsigned char *)&one==0;}
uint64_t vr_hash_key(const void *value,int32_t kind,int32_t width,uint64_t k0,uint64_t k1) {
    unsigned char boolean;uint32_t f32;uint64_t f64;uintptr_t handle;
    HashInput in={(const unsigned char *)value,1,0,hash_big_endian(),(size_t)width};
    if(kind==HASH_STRING){
        const VStr *s=*(const VStr *const *)value;
        if(s->len>HASH_STRING_DIRECT_UNITS){
            unsigned char block[16];const uint64_t print=str_fingerprint(s),length=(uint64_t)s->len;
            memcpy(block,&print,8);memcpy(block+8,&length,8);
            return sip24((HashInput){block,1,0,0,16},k0,k1);
        }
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
VStr *vr_str_concat(const VStr *a, const VStr *b) {
    if (a->len > SIZE_MAX - b->len) vr_fail(4);
    VStr *s=str_new_with_length(a->len+b->len);
    if (a->len) memcpy(s->data, a->data, a->len * sizeof(uint16_t));
    if (b->len) memcpy(s->data + a->len, b->data, b->len * sizeof(uint16_t));
    return s;
}
int32_t vr_str_len(const VStr *s) { if (s->len > INT32_MAX) vr_fail(1); return (int32_t)s->len; }
/* Shared payloads are equal without comparing units. Known different
   fingerprints prove inequality; equal fingerprints still compare units. */
int32_t vr_str_eq(const VStr *a, const VStr *b) {
    if(a->len!=b->len)return 0;
    if(!a->len || a->data==b->data)return 1;
    if(a->len>HASH_STRING_DIRECT_UNITS){
        const uint64_t left=atomic_load_explicit(&str_payload(a->data)->fingerprint,memory_order_relaxed);
        const uint64_t right=atomic_load_explicit(&str_payload(b->data)->fingerprint,memory_order_relaxed);
        if(left && right && left!=right)return 0;
    }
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
VStr *vr_text_concat(const VArr *parts) {
    size_t length=0;
    for(size_t i=0;i<parts->len;i++) {
        const VStr *part=*(VStr *const *)(parts->data+i*parts->width);
        if(part->len > SIZE_MAX-length) vr_fail(4);
        length+=part->len;
    }
    VStr *result=str_new_with_length(length);
    size_t at=0;
    for(size_t i=0;i<parts->len;i++) {
        const VStr *part=*(VStr *const *)(parts->data+i*parts->width);
        if(part->len) memcpy(result->data+at,part->data,part->len*sizeof(uint16_t));
        at+=part->len;
    }
    return result;
}
/* Read-only u16[] uses ordinary eight-byte native array cells. */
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
    atomic_store_explicit(&str_payload(s->data)->fingerprint,0,memory_order_relaxed);
    s->data[i] = (uint16_t)unit;
}
void vr_str_set(VStr *s, int32_t i, const VStr *value) {
    if (i < 0 || (size_t)i >= s->len) vr_fail(3);
    if (value->len != 1) vr_fail(6);
    uint16_t unit=value->data[0];
    str_ensure_unique(s);
    atomic_store_explicit(&str_payload(s->data)->fingerprint,0,memory_order_relaxed);
    s->data[i] = unit;
}
VArr *vr_arr_new(const void *data, size_t len, size_t width, VClone clone, VDrop drop) {
    if (len > INT32_MAX || width == 0) vr_fail(4);
    if(len && len>SIZE_MAX/width)vr_fail(4);
    size_t bytes=len*width,offset=array_inline_offset();
    int inline_data=bytes<=VR_INLINE_ARRAY_LIMIT;
    size_t tail=inline_data?(bytes?bytes:1):1;
    if(offset>SIZE_MAX-tail)vr_fail(4);
    VArr *a=allocate(1,offset+tail);
    a->len=a->cap=len;a->width=width;a->clone=clone;a->drop=drop;
    a->data=inline_data?array_inline_data(a):allocate(len,width);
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
_Static_assert(offsetof(VBox,data)%_Alignof(max_align_t)==0,"Veyra box payload alignment");
enum { WORK_ARRAY, WORK_BOX };
typedef struct { int kind; const void *source; void *target; } OwnershipJob;
typedef struct { union { OwnershipJob *items; uintptr_t drop_head; }; size_t len, cap; } ArrayWork;
_Static_assert(sizeof(ArrayWork)==24, "Veyra ownership work context ABI");
static void ownership_job(ArrayWork *work,int kind,const void *source,void *target) {
    if(work->cap==SIZE_MAX)vr_fail(8);
    if(work->len==work->cap) {
        if(work->cap>SIZE_MAX/2/sizeof(OwnershipJob)) vr_fail(4);
        size_t cap=work->cap?work->cap*2:16;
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
    if(!a->clone){if(a->len)memcpy(b->data,a->data,a->len*a->width);return b;}
    ownership_job(context,WORK_ARRAY,a,b);return b;
}
void vr_clone_finish(void *context) {
    ArrayWork *work=context;if(work->cap==SIZE_MAX)vr_fail(8);
    while(work->len) {
        OwnershipJob job=work->items[--work->len];
        if(job.kind==WORK_ARRAY) {
            const VArr *source=job.source;VArr *target=job.target;
            if(!source->clone){if(source->len)memcpy(target->data,source->data,source->len*source->width);continue;}
            for(size_t i=0;i<source->len;i++)source->clone(target->data+i*source->width,source->data+i*source->width,context);
        } else {
            VBox *box=box_header(job.target);box->type->clone(box->data,job.source,context);
        }
    }
    free(work->items);*work=(ArrayWork){0};
}
VArr *vr_arr_clone(const VArr *a) {
    ArrayWork work={0};VArr *b=vr_arr_clone_in(a,&work);vr_clone_finish(&work);return b;
}
void *vr_box_clone(const void *data,const VType *type) {
    ArrayWork work={0};void *copy=vr_box_clone_in(data,type,&work);vr_clone_finish(&work);return copy;
}
void vr_arr_drop_in(VArr *a,void *context) {
    if(!a)return;
    ArrayWork *work=drop_work(context);a->drop_next=work->drop_head;work->drop_head=(uintptr_t)a;
}
void vr_drop_finish(void *context) {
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
            if(a->drop)for(size_t i=0;i<a->len;i++)a->drop(a->data+i*a->width,context);
            array_release(a);
        }
    }
    *work=(ArrayWork){0};
}
void vr_arr_drop(VArr *a) {ArrayWork work={0};vr_arr_drop_in(a,&work);vr_drop_finish(&work);}
void vr_box_drop(void *data) {ArrayWork work={0};vr_box_drop_in(data,&work);vr_drop_finish(&work);}
void vr_shared_drop(VShared *s) {ArrayWork work={0};vr_shared_drop_in(s,&work);vr_drop_finish(&work);}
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
#ifdef VEYRA_DEV_MODULE
#define VR_THREAD_LOCAL
#else
#define VR_THREAD_LOCAL _Thread_local
#endif
static VR_THREAD_LOCAL ContextFrame *context_head;
typedef struct {void (*code)(void *);void *environment;} ContextDefaultCleanup;
typedef struct ContextDefault {ContextFrame frame;void *cleanup;struct ContextDefault *next;int closing;} ContextDefault;
static VR_THREAD_LOCAL ContextDefault *context_defaults;
static VR_THREAD_LOCAL int context_defaults_closing;
_Static_assert(sizeof(ContextDefaultCleanup)==16 && offsetof(ContextDefaultCleanup,environment)==8,"default context cleanup ABI");
#define CONTEXT_LOCAL (UINT64_C(1)<<63)
#define CONTEXT_SYNC (UINT64_C(1)<<62)
static _Atomic uint64_t context_next=1;
typedef struct ContextTypeKey {const VType *type;uint64_t id;int local;struct ContextTypeKey *next;} ContextTypeKey;
static ContextTypeKey *context_keys;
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
    while(atomic_flag_test_and_set_explicit(&context_key_lock,memory_order_acquire)){}
    for(ContextTypeKey *key=context_keys;key;key=key->next)if(key->type==type && key->local==local){
        uint64_t id=key->id;atomic_flag_clear_explicit(&context_key_lock,memory_order_release);return id;
    }
    ContextTypeKey *key=allocate(1,sizeof(ContextTypeKey));key->type=type;key->local=local;key->id=vr_context_key()|(local?CONTEXT_LOCAL:0)|(local==2?CONTEXT_SYNC:0);key->next=context_keys;context_keys=key;
    uint64_t id=key->id;atomic_flag_clear_explicit(&context_key_lock,memory_order_release);return id;
}
uint64_t vr_context_type_key(const VType *type){return context_type_key(type,0);}
uint64_t vr_context_type_local_key(const VType *type){return context_type_key(type,1);}
uint64_t vr_context_type_sync_key(const VType *type){return context_type_key(type,2);}
void vr_context_enter(ContextFrame *frame,uint64_t id,VShared *cell) {
    if(!frame || !id || (cell && !cell->strong))vr_fail(14);
    frame->previous=context_head;frame->id=id;frame->cell=vr_shared_clone(cell);context_head=frame;
}
void vr_context_leave(ContextFrame *frame) {
    if(!frame || context_head!=frame)vr_fail(14);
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
    entry->next=context_defaults;entry->closing=0;
    entry->frame=(ContextFrame){context_defaults?&context_defaults->frame:NULL,id,vr_shared_clone(cell)};
    entry->cleanup=vr_box_new(type);memcpy(entry->cleanup,body,type->width);context_defaults=entry;return 1;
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
    if(!*link)vr_fail(14);*link=entry->next;
    if(parent)parent->frame.previous=entry->next?&entry->next->frame:NULL;
    vr_box_drop(entry->cleanup);vr_shared_drop(entry->frame.cell);free(entry);return 1;
}
static ContextFrame *context_find(uint64_t id) {
    for(int chain=0;chain<2;chain++){
        ContextFrame *first=chain?(context_defaults?&context_defaults->frame:NULL):context_head;
        for(ContextFrame *frame=first;frame;frame=frame->previous)if(frame->id==id)return frame;
    }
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
    VShared *cell=vr_shared_new(type);memcpy(cell->data,value,type->width);frame->cell=cell;vr_shared_drop(old);
}
static void context_finish(void) {
    if(context_head)vr_fail(14);
    context_defaults_closing=1;
    for(ContextDefault *entry=context_defaults;entry;entry=entry->next){
        ContextDefaultCleanup callback;memcpy(&callback,entry->cleanup,sizeof(callback));callback.code(callback.environment);
        if(context_head)vr_fail(14);
    }
    while(context_defaults){ContextDefault *entry=context_defaults;context_defaults=entry->next;vr_box_drop(entry->cleanup);vr_shared_drop(entry->frame.cell);free(entry);}
    while(context_keys){ContextTypeKey *key=context_keys;context_keys=key->next;free(key);}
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
enum {TASK_QUEUED,TASK_RUNNING,TASK_WAITING,TASK_FINISHING};
typedef struct VTask {
    struct VTask *next,*all_next,*cancel_next;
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
static VR_THREAD_LOCAL VTask *task_cancel_head,*task_cancel_tail;
static void task_cancel_drain(void);
void vr_task_construct_enter(void){if(task_constructing==SIZE_MAX)vr_fail(15);task_constructing++;}
void vr_task_construct_leave(void){if(!task_constructing)vr_fail(15);task_constructing--;if(!task_constructing)task_cancel_drain();}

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
    context_head=activation->frames;
}
void vr_execution_leave(ExecutionActivation *activation){
    if(!activation || context_head!=activation->frames)vr_fail(14);
    context_head=activation->previous;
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
        ContextFrame *previous=context_head;context_head=job->count?job->bindings:NULL;
        VStr *error=job->callback(job->work);
        if(context_head!=(job->count?job->bindings:NULL))vr_fail(19);
        context_head=previous;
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
    task_current=task;context_head=task->count?task->bindings:NULL;return previous;
}
static void task_after(VTask *task,TaskActivation previous) {
    if(task_current!=task || context_head!=(task->count?task->bindings:NULL))vr_fail(15);
    context_head=previous.context;task_current=previous.task;
}
static void task_destroy(VTask *task) {
    timer_remove(task);
    if(task->state==TASK_QUEUED)task_unqueue(task);
    VTask **at=&task_all;
    while(*at && *at!=task)at=&(*at)->all_next;
    if(!*at)vr_fail(15);
    *at=task->all_next;task->state=TASK_FINISHING;task->cancelled=1;
    TaskActivation previous=task_before(task);
    while(task->finalizers){
        TaskFinalizer *finalizer=task->finalizers;task->finalizers=finalizer->next;
        TaskFinishCallback callback;memcpy(&callback,finalizer->callback,sizeof(callback));
        callback.code(callback.environment);vr_box_drop(finalizer->callback);free(finalizer);
    }
    vr_box_drop(task->callback);task_after(task,previous);
    for(size_t i=0;i<task->count;i++)vr_shared_drop(task->bindings[i].cell);
    free(task->bindings);free(task);
}
static uint64_t task_spawn(const VType *type,const void *callback,int stepping) {
    if(!type || type->width!=sizeof(TaskCallback) || !callback)vr_fail(15);
    TaskCallback function;memcpy(&function,callback,sizeof(function));
    if(!function.code)vr_fail(7);
    VTask *task=allocate(1,sizeof(VTask));
    *task=(VTask){0};task->timer_index=SIZE_MAX;task->id=vr_context_key();task->trigger=task_current?task_current->id:0;task->stepping=stepping;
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
    task->cancelled=1;timer_remove(task);task->cancel_next=NULL;
    if(task_cancel_tail)task_cancel_tail->cancel_next=task;else task_cancel_head=task;
    task_cancel_tail=task;task_cancel_drain();return 1;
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
    if(task_head || task_tail || task_timer_len || task_timers || task_cancel_head || task_cancel_tail || task_constructing || task_cancelling)vr_fail(15);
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
    size_t next=a->cap ? a->cap : 4;
    while(next < capacity) next=next > INT32_MAX/2 ? INT32_MAX : next*2;
    if(next > SIZE_MAX/a->width) vr_fail(4);
    unsigned char *data;
    if(array_is_inline(a)) {
        data=allocate(next,a->width);
        if(a->len)memcpy(data,a->data,a->len*a->width);
    } else {
        data=realloc(a->data,next*a->width);if(!data)vr_fail(4);
    }
    a->data=data;a->cap=next;
}
/* Append a checked UTF-16 range to a Veyra u16[] in one reserve operation.
   Each element occupies an eight-byte runtime cell; the uint16_t payload is
   native-endian at the beginning of the cell and the remaining bytes are zero. */
void vr_text_builder_append_range(VArr *units,const VStr *text,int32_t start,int32_t end) {
    if(!units || !text || units->width!=8 || units->len>INT32_MAX) vr_fail(4);
    if(start<0 || end<start || (size_t)end>text->len) vr_fail(3);
    size_t count=(size_t)(end-start);
    if(count>(size_t)INT32_MAX-units->len) vr_fail(4);
    if(count && !text->data) vr_fail(4);
    size_t old_len=units->len;
    size_t new_len=old_len+count;
    if(count) array_reserve(units,new_len);
    for(size_t i=0;i<count;i++) {
        unsigned char *cell=units->data+(old_len+i)*units->width;
        memset(cell,0,units->width);
        memcpy(cell,&text->data[(size_t)start+i],sizeof(uint16_t));
    }
    units->len=new_len;
}
void vr_arr_append_all(VArr *a,VArr *insert) {
    if(a==insert || a->width!=insert->width || insert->len>INT32_MAX-a->len) vr_fail(4);
    size_t length=a->len+insert->len;
    array_reserve(a,length);
    if(insert->len) memcpy(a->data+a->len*a->width,insert->data,insert->len*a->width);
    a->len=length;
    array_release(insert);
}
void vr_arr_reserve(VArr *a,int32_t capacity) {
    if(capacity < 0) vr_fail(4);
    array_reserve(a,(size_t)capacity);
}
int32_t vr_arr_capacity(const VArr *a) {return (int32_t)a->cap;}
void vr_arr_append(VArr *a,const void *value) {
    array_reserve(a,a->len+1);
    memcpy(a->data+a->len*a->width,value,a->width);a->len++;
}
void vr_arr_push(VArr *a,const void *value) {
    array_reserve(a,a->len+1);
    if(!a->clone){memcpy(a->data+a->len*a->width,value,a->width);a->len++;return;}
    ArrayWork work={0};a->clone(a->data+a->len*a->width,value,&work);vr_clone_finish(&work);a->len++;
}
void vr_arr_clear(VArr *a) {
    ArrayWork work={0};
    if(a->drop)for(size_t i=0;i<a->len;i++) a->drop(a->data+i*a->width,&work);
    vr_drop_finish(&work);a->len=0;
}
void vr_arr_swap(VArr *a,int32_t first,int32_t second) {
    unsigned char *left=vr_arr_at(a,first),*right=vr_arr_at(a,second);
    for(size_t i=0;i<a->width;i++) {unsigned char value=left[i];left[i]=right[i];right[i]=value;}
}
/* Transfer one complete element into caller-owned, padded storage. */
void vr_arr_remove(void *output,VArr *a,int32_t index) {
    unsigned char *slot=vr_arr_at(a,index);
    memcpy(output,slot,a->width);
    memmove(slot,slot+a->width,(a->len-(size_t)index-1)*a->width);
    a->len--;
    memset(a->data+a->len*a->width,0,a->width);
}
static size_t slice_index(int32_t i,size_t len);
/* The caller transfers the insertion array. Removed values transfer to result;
   both directions preserve unique ownership without invoking clone callbacks. */
VArr *vr_arr_splice(VArr *a,int32_t start,int32_t count,VArr *insert) {
    size_t at=slice_index(start,a->len);
    size_t removed=count < 0 ? 0 : (size_t)count;
    if(removed > a->len-at) removed=a->len-at;
    if(insert->len > INT32_MAX-(a->len-removed)) vr_fail(4);
    size_t length=a->len-removed+insert->len;
    VArr *result=vr_arr_new(a->data+at*a->width,removed,a->width,a->clone,a->drop);
    array_reserve(a,length);
    memmove(a->data+(at+insert->len)*a->width,a->data+(at+removed)*a->width,(a->len-at-removed)*a->width);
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
_Noreturn void vr_panic(const VStr *s) { fputs("Veyra panic: ",stderr); print_string(stderr,s); exit(70); }
int32_t vr_float_to_int(double d) { if(!isfinite(d) || d < -2147483648.0 || d >= 2147483648.0) vr_fail(5); return (int32_t)d; }
typedef struct State { VStr *key; int32_t value; struct State *next; } State;
static State *states;
static void (*ui_runtime_cleanup)(void);
int32_t vr_path_is_windows(void) {
#ifdef _WIN32
    return 1;
#else
    return 0;
#endif
}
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
void vr_runtime_end(void) { if(ui_runtime_cleanup){ui_runtime_cleanup();ui_runtime_cleanup=NULL;} task_finish(); if(dispatch_running || dispatch_head || dispatch_tail)vr_fail(19);context_finish(); while(states) {State *s=states;states=s->next;vr_str_drop(s->key);free(s);} string_header_finish(); }

/* Stable out-pointer ABI: all present Result payloads occupy one 8-byte word. */
typedef struct { uint64_t tag; union { VStr *text; VArr *items; int32_t integer; uint8_t boolean; double floating; } payload; } VResult;
_Static_assert(sizeof(VResult)==16,"Veyra Result ABI requires 64-bit pointers");
static VStr *ascii_string(const char *text) {
    size_t len=strlen(text);uint16_t small[64];
    uint16_t *units=len<=64?small:allocate(len,sizeof(uint16_t));
    for(size_t i=0;i<len;i++) units[i]=(unsigned char)text[i];
    VStr *s=vr_str_new(units,len);if(units!=small)free(units);return s;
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
void vr_from_unit(VResult *out,int32_t value) {
    memset(out,0,sizeof(*out));
    if(value<0 || value>65535){result_error(out,"code unit must be between 0 and 65535");return;}
    uint16_t unit=(uint16_t)value;out->tag=1;out->payload.text=vr_str_new(&unit,1);
}
static size_t slice_index(int32_t i,size_t len) {
    if(i>=0) return (size_t)i<len?(size_t)i:len;
    size_t magnitude=(size_t)(-(int64_t)i);return magnitude>len?0:len-magnitude;
}
VStr *vr_slice(const VStr *s,int32_t start,int32_t end) {
    size_t a=slice_index(start,s->len),b=slice_index(end,s->len);
    return vr_str_new(s->data+a,b>a?b-a:0);
}
int32_t vr_index_of(const VStr *s,const VStr *needle,int32_t start) {
    size_t at=start<0?0:(size_t)start;if(at>s->len) at=s->len;
    if(needle->len>s->len-at) return -1;
    for(size_t i=at;i<=s->len-needle->len;i++) {
        if(!needle->len || memcmp(s->data+i,needle->data,needle->len*sizeof(uint16_t))==0) {
            if(i>INT32_MAX) vr_fail(1);return (int32_t)i;
        }
    }
    return -1;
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

/* Strict conversion for files: malformed UTF-8 or unpaired UTF-16 is an error. */
static VStr *decode_utf8(const unsigned char *bytes,size_t len) {
    uint16_t *units=allocate(len,sizeof(uint16_t));size_t n=0;
    for(size_t i=0;i<len;) {
        uint32_t cp=bytes[i++],minimum=0;size_t extra=0;
        if(cp<0x80) {}
        else if(cp>=0xC2 && cp<=0xDF) {cp&=31;extra=1;minimum=0x80;}
        else if(cp>=0xE0 && cp<=0xEF) {cp&=15;extra=2;minimum=0x800;}
        else if(cp>=0xF0 && cp<=0xF4) {cp&=7;extra=3;minimum=0x10000;}
        else {free(units);return NULL;}
        if(extra>len-i) {free(units);return NULL;}
        for(size_t j=0;j<extra;j++){uint32_t next=bytes[i++];if((next&0xC0)!=0x80){free(units);return NULL;}cp=(cp<<6)|(next&63);}
        if(cp<minimum || cp>0x10FFFF || (cp>=0xD800 && cp<=0xDFFF)) {free(units);return NULL;}
        if(cp<0x10000) units[n++]=(uint16_t)cp;
        else {cp-=0x10000;units[n++]=(uint16_t)(0xD800+(cp>>10));units[n++]=(uint16_t)(0xDC00+(cp&1023));}
    }
    VStr *s=vr_str_new(units,n);free(units);return s;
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
#ifdef _WIN32
#include <wchar.h>
#endif
static FILE *open_text(const VStr *path,int writing) {
    for(size_t i=0;i<path->len;i++) if(path->data[i]==0) return NULL;
#ifdef _WIN32
    _Static_assert(sizeof(wchar_t)==2,"Windows paths require 16-bit wchar_t");
    if(path->len==SIZE_MAX) vr_fail(4);
    wchar_t *name=allocate(path->len+1,sizeof(wchar_t));
    if(path->len) memcpy(name,path->data,path->len*sizeof(wchar_t));name[path->len]=0;
    FILE *f=_wfopen(name,writing?L"wb":L"rb");free(name);return f;
#else
    size_t len;unsigned char *name=encode_utf8(path,&len);if(!name) return NULL;
    FILE *f=fopen((const char *)name,writing?"wb":"rb");free(name);return f;
#endif
}
void vr_read_text(VResult *out,const VStr *path) {
    FILE *f=open_text(path,0);if(!f){result_error(out,"cannot open file for reading");return;}
    size_t len=0,cap=4096;unsigned char *bytes=allocate(cap,1);
    for(;;) {
        size_t count=fread(bytes+len,1,cap-len,f);len+=count;
        if(len<cap) break;
        if(cap>SIZE_MAX/2) vr_fail(4);cap*=2;
        unsigned char *next=realloc(bytes,cap);if(!next) vr_fail(4);bytes=next;
    }
    int failed=ferror(f);if(fclose(f)!=0) failed=1;
    if(failed){free(bytes);result_error(out,"cannot read file");return;}
    VStr *text=decode_utf8(bytes,len);free(bytes);
    if(!text){result_error(out,"file is not valid UTF-8");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.text=text;
}
void vr_write_text(VResult *out,const VStr *path,const VStr *text) {
    size_t len;unsigned char *bytes=encode_utf8(text,&len);
    if(!bytes){result_error(out,"text contains an unpaired UTF-16 surrogate");return;}
    FILE *f=open_text(path,1);if(!f){free(bytes);result_error(out,"cannot open file for writing");return;}
    int failed=fwrite(bytes,1,len,f)!=len;free(bytes);if(fclose(f)!=0) failed=1;
    if(failed){result_error(out,"cannot write file");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.boolean=1;
}

static void file_byte_copy(void *dst,const void *src,void *context) {
    (void)context;memcpy(dst,src,sizeof(uint8_t));
}
static void file_byte_drop(void *slot,void *context) {(void)slot;(void)context;}
void vr_read_bytes(VResult *out,const VStr *path) {
    FILE *f=open_text(path,0);if(!f){result_error(out,"cannot open file for reading");return;}
    VArr *values=vr_arr_new(NULL,0,8,file_byte_copy,file_byte_drop);
    unsigned char bytes[4096];int failed=0;
    for(;;){
        size_t count=fread(bytes,1,sizeof(bytes),f);
        if(count>(size_t)INT32_MAX-values->len){failed=2;break;}
        array_reserve(values,values->len+count);
        for(size_t i=0;i<count;i++)values->data[(values->len+i)*values->width]=bytes[i];
        values->len+=count;
        if(count<sizeof(bytes))break;
    }
    if(ferror(f))failed=1;if(fclose(f)!=0)failed=1;
    if(failed){vr_arr_drop(values);result_error(out,failed==2?"file exceeds native array length limit":"cannot read file");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.items=values;
}
void vr_write_bytes(VResult *out,const VStr *path,const VArr *values) {
    if(!values || values->width!=8 || values->len>INT32_MAX)vr_fail(5);
    FILE *f=open_text(path,1);if(!f){result_error(out,"cannot open file for writing");return;}
    unsigned char bytes[4096];size_t at=0;int failed=0;
    while(at<values->len){
        size_t count=values->len-at;if(count>sizeof(bytes))count=sizeof(bytes);
        for(size_t i=0;i<count;i++)bytes[i]=values->data[(at+i)*values->width];
        if(fwrite(bytes,1,count,f)!=count){failed=1;break;}at+=count;
    }
    if(fclose(f)!=0)failed=1;
    if(failed){result_error(out,"cannot write file");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.boolean=1;
}

/* Directory operations use native paths. A directory snapshot is bounded and
   owns its strings; errors discard the whole snapshot, never a partial list. */
#ifdef _WIN32
typedef wchar_t VFileChar;
#else
typedef unsigned char VFileChar;
#endif
static VFileChar *file_name(const VStr *path) {
    if(!path->len)return NULL;
    for(size_t i=0;i<path->len;i++)if(!path->data[i])return NULL;
#ifdef _WIN32
    _Static_assert(sizeof(wchar_t)==2,"Windows paths require 16-bit wchar_t");
    if(path->len==SIZE_MAX)vr_fail(4);
    wchar_t *name=allocate(path->len+1,sizeof(wchar_t));
    memcpy(name,path->data,path->len*sizeof(wchar_t));name[path->len]=0;return name;
#else
    size_t len;return encode_utf8(path,&len);
#endif
}
/* 0 absent, 1 regular file, 2 directory, 3 other including a symbolic link. */
static int file_kind(const VFileChar *name,int *kind) {
#ifdef _WIN32
    DWORD attributes=GetFileAttributesW(name);
    if(attributes==INVALID_FILE_ATTRIBUTES){DWORD e=GetLastError();if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND){*kind=0;return 1;}return 0;}
    *kind=(attributes&FILE_ATTRIBUTE_REPARSE_POINT)?3:((attributes&FILE_ATTRIBUTE_DIRECTORY)?2:1);return 1;
#else
    struct stat entry;
    if(lstat((const char *)name,&entry)!=0){if(errno==ENOENT||errno==ENOTDIR){*kind=0;return 1;}return 0;}
    *kind=S_ISREG(entry.st_mode)?1:(S_ISDIR(entry.st_mode)?2:3);return 1;
#endif
}
static void file_bool_result(VResult *out,int value){memset(out,0,sizeof(*out));out->tag=1;out->payload.boolean=(uint8_t)(value!=0);}
void vr_file_kind(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
    int kind=0;int success=file_kind(name,&kind);free(name);
    if(!success){result_error(out,"cannot inspect filesystem path");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.integer=kind;
}
#ifdef _WIN32
/* Convert only DOS/UNC volume paths which std/path can currently represent. */
static int file_windows_unc_valid(const wchar_t *buffer,size_t length,size_t start) {
    size_t i=start;while(i<length&&buffer[i]!=L'\\')i++;
    if(i==start||i==length)return 0;
    size_t share=++i;while(i<length&&buffer[i]!=L'\\')i++;
    return i>share;
}
static wchar_t file_windows_upper(wchar_t value) {
    return value>=L'a'&&value<=L'z' ? value-(L'a'-L'A') : value;
}
static int file_windows_safe_component(const wchar_t *part,size_t length) {
    if(!length || part[length-1]==L'.' || part[length-1]==L' ')return 0;
    for(size_t i=0;i<length;i++){
        wchar_t c=part[i];
        if(c<32 || c==L':' || c==L'/' || c==L'?' || c==L'*' || c==L'"' || c==L'<' || c==L'>' || c==L'|')return 0;
    }
    size_t base=0;while(base<length&&part[base]!=L'.')base++;
    while(base>0&&part[base-1]==L' ')base--;
    if(base==3){
        wchar_t a=file_windows_upper(part[0]),b=file_windows_upper(part[1]),c=file_windows_upper(part[2]);
        if((a==L'C'&&b==L'O'&&c==L'N')||(a==L'P'&&b==L'R'&&c==L'N')||
           (a==L'A'&&b==L'U'&&c==L'X')||(a==L'N'&&b==L'U'&&c==L'L'))return 0;
    }
    if(base==4){
        wchar_t a=file_windows_upper(part[0]),b=file_windows_upper(part[1]),c=file_windows_upper(part[2]),d=part[3];
        if(((a==L'C'&&b==L'O'&&c==L'M')||(a==L'L'&&b==L'P'&&c==L'T')) &&
           ((d>=L'1'&&d<=L'9')||d==0x00B9||d==0x00B2||d==0x00B3))return 0;
    }
    if(base==6 && file_windows_upper(part[0])==L'C' && file_windows_upper(part[1])==L'L' &&
       file_windows_upper(part[2])==L'O' && file_windows_upper(part[3])==L'C' &&
       file_windows_upper(part[4])==L'K' && part[5]==L'$')return 0;
    if(base==6 && file_windows_upper(part[0])==L'C' && file_windows_upper(part[1])==L'O' &&
       file_windows_upper(part[2])==L'N' && file_windows_upper(part[3])==L'I' &&
       file_windows_upper(part[4])==L'N' && part[5]==L'$')return 0;
    if(base==7 && file_windows_upper(part[0])==L'C' && file_windows_upper(part[1])==L'O' &&
       file_windows_upper(part[2])==L'N' && file_windows_upper(part[3])==L'O' &&
       file_windows_upper(part[4])==L'U' && file_windows_upper(part[5])==L'T' && part[6]==L'$')return 0;
    return 1;
}
static VStr *file_windows_canonical(const wchar_t *buffer,size_t length,const char **error) {
    size_t offset=0;int unc=0;
    if(length>=4&&buffer[0]==L'\\'&&buffer[1]==L'\\'&&buffer[2]==L'?'&&buffer[3]==L'\\'){
        if(length>=8&&buffer[4]==L'U'&&buffer[5]==L'N'&&buffer[6]==L'C'&&buffer[7]==L'\\'&&file_windows_unc_valid(buffer,length,8)){offset=8;unc=1;}
        else if(length>=7&&((buffer[4]>=L'A'&&buffer[4]<=L'Z')||(buffer[4]>=L'a'&&buffer[4]<=L'z'))&&buffer[5]==L':'&&buffer[6]==L'\\')offset=4;
        else{*error="unsupported canonical Windows path";return NULL;}
    } else if(!((length>=3&&((buffer[0]>=L'A'&&buffer[0]<=L'Z')||(buffer[0]>=L'a'&&buffer[0]<=L'z'))&&buffer[1]==L':'&&buffer[2]==L'\\') ||
                (length>=2&&buffer[0]==L'\\'&&buffer[1]==L'\\'&&file_windows_unc_valid(buffer,length,2)))) {
        *error="unsupported canonical Windows path";return NULL;
    }
    size_t count=length-offset+(unc?2:0);
    if(count>=260){*error="canonical Windows path exceeds current path limit";return NULL;}
    size_t start=unc?offset:(buffer[offset]==L'\\'?offset+2:offset+3);
    for(size_t i=start;i<=length;i++){
        if(i==length||buffer[i]==L'\\'){
            if(i>start&&!file_windows_safe_component(buffer+start,i-start)){
                *error="canonical Windows path requires an extended prefix";return NULL;
            }
            start=i+1;
        }
    }
    if(unc){
        uint16_t *units=allocate(count,sizeof(uint16_t));units[0]='\\';units[1]='\\';
        if(length>offset)memcpy(units+2,buffer+offset,(length-offset)*sizeof(uint16_t));
        VStr *value=vr_str_new(units,count);free(units);return value;
    }
    return vr_str_new((const uint16_t *)buffer+offset,count);
}
#endif
void vr_file_canonicalize(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
#ifdef _WIN32
    HANDLE handle=CreateFileW(name,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,NULL);
    free(name);
    if(handle==INVALID_HANDLE_VALUE){result_error(out,"cannot canonicalize filesystem path");return;}
    DWORD needed=GetFinalPathNameByHandleW(handle,NULL,0,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(!needed||needed>32768){CloseHandle(handle);result_error(out,"cannot canonicalize filesystem path");return;}
    wchar_t *buffer=allocate((size_t)needed+1,sizeof(wchar_t));
    DWORD length=GetFinalPathNameByHandleW(handle,buffer,needed+1,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(!length||length>needed){free(buffer);CloseHandle(handle);result_error(out,"cannot canonicalize filesystem path");return;}
    const char *error=NULL;VStr *value=file_windows_canonical(buffer,(size_t)length,&error);free(buffer);
    if(!value){CloseHandle(handle);result_error(out,error);return;}
    /* Removing the extended prefix can change Win32 name resolution. Reopen
       the ordinary spelling and verify it still names the same filesystem
       object; never return a different file or a DOS device by accident. */
    VFileChar *ordinary=file_name(value);
    HANDLE check=ordinary?CreateFileW(ordinary,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,NULL):INVALID_HANDLE_VALUE;
    free(ordinary);BY_HANDLE_FILE_INFORMATION original,after;
    int same=check!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle,&original) && GetFileInformationByHandle(check,&after) &&
        (original.nFileIndexHigh||original.nFileIndexLow) && original.dwVolumeSerialNumber==after.dwVolumeSerialNumber &&
        original.nFileIndexHigh==after.nFileIndexHigh && original.nFileIndexLow==after.nFileIndexLow;
    if(check!=INVALID_HANDLE_VALUE)CloseHandle(check);CloseHandle(handle);
    if(!same){vr_str_drop(value);result_error(out,"canonical Windows path cannot be represented safely without an extended prefix");return;}
#else
    char *resolved=realpath((const char *)name,NULL);free(name);
    if(!resolved){result_error(out,"cannot canonicalize filesystem path");return;}
    VStr *value=decode_utf8((const unsigned char *)resolved,strlen(resolved));vr_free_external(resolved);
    if(!value){result_error(out,"canonical filesystem path is not valid UTF-8");return;}
#endif
    memset(out,0,sizeof(*out));out->tag=1;out->payload.text=value;
}
void vr_file_create_directory(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
#ifdef _WIN32
    int created=CreateDirectoryW(name,NULL)!=0;DWORD error=created?0:GetLastError();
    int already=error==ERROR_ALREADY_EXISTS;
#else
    int created=mkdir((const char *)name,0777)==0;int error=created?0:errno;
    int already=error==EEXIST;
#endif
    int kind=0;int existing=already&&file_kind(name,&kind)&&kind==2;free(name);
    if(!created&&!existing){result_error(out,"cannot create directory");return;}
    file_bool_result(out,created);
}
static void file_string_copy(void *dst,const void *src,void *context){(void)context;*(VStr **)dst=vr_str_clone(*(VStr *const *)src);}
static void file_string_drop(void *slot,void *context){(void)context;vr_str_drop(*(VStr **)slot);}
static int file_add_name(VArr *items,VStr *value,size_t *units){
    if(items->len>=1000000 || value->len>33554432-*units){vr_str_drop(value);return 0;}
    array_reserve(items,items->len+1);((VStr **)items->data)[items->len++]=value;*units+=value->len;return 1;
}
void vr_file_read_directory(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
    VArr *items=vr_arr_new(NULL,0,sizeof(VStr *),file_string_copy,file_string_drop);size_t units=0;int failed=0;
#ifdef _WIN32
    size_t len=path->len;
    for(size_t i=0;i<len;i++)if(name[i]==L'*'||(name[i]==L'?'&&!(i==2&&len>=4&&name[0]==L'\\'&&name[1]==L'\\'&&name[3]==L'\\'))){failed=1;break;}
    if(!failed){
        if(len>SIZE_MAX-3)vr_fail(4);wchar_t *pattern=allocate(len+3,sizeof(wchar_t));memcpy(pattern,name,len*sizeof(wchar_t));
        size_t at=len;if(pattern[at-1]!=L'\\'&&pattern[at-1]!=L'/'&&pattern[at-1]!=L':')pattern[at++]=L'\\';pattern[at++]=L'*';pattern[at]=0;
        WIN32_FIND_DATAW entry;HANDLE search=FindFirstFileW(pattern,&entry);DWORD find_error=search==INVALID_HANDLE_VALUE?GetLastError():0;free(pattern);
        if(search==INVALID_HANDLE_VALUE){
            DWORD attributes=GetFileAttributesW(name);
            if(find_error!=ERROR_FILE_NOT_FOUND||attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY))failed=1;
        }else{
            for(;;){
                const wchar_t *text=entry.cFileName;
                if(!(text[0]==L'.'&&(text[1]==0||(text[1]==L'.'&&text[2]==0)))){
                    VStr *value=vr_str_new((const uint16_t *)text,wcslen(text));if(!file_add_name(items,value,&units)){failed=2;break;}
                }
                if(!FindNextFileW(search,&entry)){if(GetLastError()!=ERROR_NO_MORE_FILES)failed=1;break;}
            }
            if(!FindClose(search))failed=1;
        }
    }
#else
    DIR *directory=opendir((const char *)name);
    if(!directory)failed=1;
    else{
        for(;;){
            errno=0;struct dirent *entry=readdir(directory);if(!entry){if(errno)failed=1;break;}
            const char *text=entry->d_name;if(text[0]=='.'&&(text[1]==0||(text[1]=='.'&&text[2]==0)))continue;
            VStr *value=decode_utf8((const unsigned char *)text,strlen(text));if(!value){failed=3;break;}
            if(!file_add_name(items,value,&units)){failed=2;break;}
        }
        if(closedir(directory)!=0)failed=1;
    }
#endif
    free(name);
    if(failed){vr_arr_drop(items);result_error(out,failed==2?"directory snapshot exceeds its limit":failed==3?"directory entry is not valid UTF-8":"cannot read directory");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.items=items;
}
void vr_file_remove(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
#ifdef _WIN32
    int success=DeleteFileW(name)!=0;
#else
    int success=unlink((const char *)name)==0;
#endif
    free(name);if(!success){result_error(out,"cannot remove file");return;}file_bool_result(out,1);
}
void vr_file_remove_directory(VResult *out,const VStr *path) {
    VFileChar *name=file_name(path);if(!name){result_error(out,"invalid filesystem path");return;}
#ifdef _WIN32
    int success=RemoveDirectoryW(name)!=0;
#else
    int success=rmdir((const char *)name)==0;
#endif
    free(name);if(!success){result_error(out,"cannot remove directory");return;}file_bool_result(out,1);
}

/* Process arguments are read lazily. Dev libraries have no program argv. */
static int process_argc=-1;
static char **process_argv;
void vr_set_args(int32_t count,char **arguments) {process_argc=count;process_argv=arguments;}
static void process_string_copy(void *dst,const void *src,void *context) {
    (void)context;*(VStr **)dst=vr_str_clone(*(VStr *const *)src);
}
static void process_string_drop(void *slot,void *context) {
    (void)context;vr_str_drop(*(VStr **)slot);
}
void vr_process_args(VResult *out) {
    if(process_argc<0){result_error(out,"program arguments are unavailable in dev modules");return;}
#ifdef _WIN32
    int count=0;LPWSTR *arguments=CommandLineToArgvW(GetCommandLineW(),&count);
    if(!arguments){result_error(out,"cannot read process arguments");return;}
#else
    int count=process_argc;char **arguments=process_argv;
#endif
    size_t len=count>0?(size_t)count-1:0;
    VArr *values=vr_arr_new(NULL,len,sizeof(VStr *),process_string_copy,process_string_drop);
    values->len=0;
    for(size_t i=0;i<len;i++) {
#ifdef _WIN32
        VStr *value=vr_str_new((const uint16_t *)arguments[i+1],wcslen(arguments[i+1]));
#else
        VStr *value=decode_utf8((const unsigned char *)arguments[i+1],strlen(arguments[i+1]));
        if(!value){vr_arr_drop(values);result_error(out,"process argument is not valid UTF-8");return;}
#endif
        ((VStr **)values->data)[i]=value;values->len++;
    }
#ifdef _WIN32
    LocalFree(arguments);
#endif
    memset(out,0,sizeof(*out));out->tag=1;out->payload.items=values;
}
