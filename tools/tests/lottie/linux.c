#include "callbacks.h"
#include <stdarg.h>

typedef void (*done_fn)(void *, void *, uint32_t);
static void *surface = (void *)(uintptr_t)10;
static void *display = (void *)(uintptr_t)20;
static int interface, proxy, pending, dispatches, giveUp;
static done_fn *borrowed;
static int64_t elapsed;

void *host_symbol(void *handle, const char *name) {
    if (!strcmp(name, "wl_callback_interface")) return &interface;
    return callback(handle, name, "teyraLottieWaylandDone");
}
uint32_t host_proxyVersion(void *ptr) { assert(ptr == surface); return 6; }
void *host_marshalFlags(void *ptr, uint32_t opcode, void *type, uint32_t version, uint32_t flags, ...) {
    assert(ptr == surface && opcode == 3 && type == &interface && version == 6 && !flags);
    va_list args;
    va_start(args, flags);
    assert(va_arg(args, void *) == NULL);
    va_end(args);
    assert(!pending);
    pending = 1;
    return &proxy;
}
int host_proxyAddListener(void *ptr, done_fn *table, void *data) {
    assert(ptr == &proxy && pending && table && *table && !data);
    if (giveUp) return -1;
    borrowed = table;
    return 0;
}
int host_clockGet(int clock, int64_t *timespec) {
    assert(clock == 1);
    timespec[0] = 864000;
    timespec[1] = elapsed;
    elapsed += 16666667;
    return 0;
}
int host_displayDispatch(void *ptr) {
    assert(ptr == display && pending && borrowed);
    // First deliver unrelated input. The second dispatch finishes the frame.
    if (++dispatches % 2 == 0) (*borrowed)(NULL, &proxy, 50);
    return 1;
}
void host_destroy(void *ptr) {
    assert(ptr == &proxy && pending);
    pending = 0;
    borrowed = NULL;
}
int hostLive(void) { return pending; }
void hostFail(int value) { giveUp = value; }
