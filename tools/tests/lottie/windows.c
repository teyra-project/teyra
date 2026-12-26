#include <assert.h>
#include <stdint.h>

static int handle;
static int live;
static uint64_t now = 864000000000000;
void *host_createTimer(void *attrs, void *name, uint32_t flags, uint32_t access) {
    assert(!attrs && !name && flags == 2 && access && !live);
    live = 1;
    return &handle;
}
int host_setTimer(void *timer, int64_t *due, int32_t period, void *fn, void *ctx, int resume) {
    assert(live && timer == &handle && *due == -83333 && !period && !fn && !ctx && !resume);
    return 1;
}
uint32_t host_wait(void *timer, uint32_t timeout) {
    assert(live && timer == &handle && timeout > 0 && timeout <= 1000);
    now += 8333333;
    return 0;
}
int host_closeHandle(void *timer) {
    assert(live && timer == &handle);
    live = 0;
    return 1;
}
uint64_t host_clock(void) { return now; }
int hostLive(void) { return live; }
