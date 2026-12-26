#include "callbacks.h"

static int screen, link, target, loop, mode, object;
static void *modeAddress = &mode;
static void (*tick)(void *, void *, void *);
static double timestamp;
static int live, paused;
static bool registered;
static const char *selectors[] = {
    "alloc", "init", "lottieTick:", "maximumFramesPerSecond", "mainScreen",
    "displayLinkWithTarget:selector:", "setPreferredFramesPerSecond:", "setPaused:",
    "timestamp", "invalidate", "mainRunLoop", "addToRunLoop:forMode:"
};

void *host_class(const char *name) {
    if (!strcmp(name, "TeyraLottieDisplayTarget") && !registered) return NULL;
    return &object;
}
void *host_selector(const char *name) {
    for (int i = 0; i < sizeof selectors / sizeof *selectors; ++i)
        if (!strcmp(selectors[i], name)) return (void *)selectors[i];
    assert(0);
}
void *host_symbol(void *handle, const char *name) {
    if (!strcmp(name, "kCFRunLoopCommonModes")) return &modeAddress;
    return callback(handle, name, "teyraLottieDisplayTick");
}
void *host_allocateClassPair(void *parent, const char *name, uint64_t extra) {
    assert(parent && !strcmp(name, "TeyraLottieDisplayTarget") && !extra);
    return &object;
}
void host_registerClassPair(void *cls) { assert(cls == &object); registered = true; }
void host_disposeClass(void *cls) { assert(0); }
bool host_addMethod(void *cls, const char *selector, void *method, const char *encoding) {
    assert(cls == &object && !strcmp(selector, "lottieTick:") && !strcmp(encoding, "v@:@"));
    tick = method;
    return method != NULL;
}
void *host_sendObject(void *receiver, const char *selector) {
    if (!strcmp(selector, "mainRunLoop")) return &loop;
    if (!strcmp(selector, "mainScreen")) return &screen;
    if (!strcmp(selector, "alloc")) { ++live; return &target; }
    assert(!strcmp(selector, "init") && receiver == &target);
    return receiver;
}
int64_t host_sendI64(void *receiver, const char *selector) {
    assert(receiver == &screen && !strcmp(selector, "maximumFramesPerSecond"));
    return 120;
}
void *host_sendObject2(void *receiver, const char *selector, void *first, const char *second) {
    assert(!strcmp(selector, "displayLinkWithTarget:selector:"));
    assert(first == &target && !strcmp(second, "lottieTick:"));
    paused = 0;
    return &link;
}
void *host_retain(void *ptr) { assert(ptr == &link); ++live; return ptr; }
void host_release(void *ptr) { assert(ptr && live > 0); --live; }
void host_sendVoidI64(void *receiver, const char *selector, int64_t hz) {
    assert(!strcmp(selector, "setPreferredFramesPerSecond:") && hz == 120);
}
void host_sendVoid2(void *receiver, const char *selector, void *first, void *second) {
    assert(receiver == &link && !strcmp(selector, "addToRunLoop:forMode:"));
    assert(first == &loop && second == &mode);
}
void host_sendVoidBool(void *receiver, const char *selector, int8_t flag) {
    assert(receiver == &link && !strcmp(selector, "setPaused:"));
    paused = flag;
}
void host_sendVoid(void *receiver, const char *selector) {
    assert(receiver == &link && !strcmp(selector, "invalidate"));
    paused = 1;
}
double host_sendReal(void *receiver, const char *selector) {
    assert(receiver == &link && !paused && !strcmp(selector, "timestamp"));
    return timestamp;
}
void hostTick(double seconds, bool stale) {
    assert(tick);
    timestamp = seconds;
    tick(&target, NULL, stale ? &object : &link);
}
int hostLive(void) { return live; }
