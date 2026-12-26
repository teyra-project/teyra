#include "callbacks.h"

static int choreographer;
static int posted;
static void (*nextFrame)(int64_t, void *);
static void *ticket;
static void *previous;

void *host_instance(void) { return &choreographer; }
void *host_symbol(void *handle, const char *name) {
    return callback(handle, name, "teyraLottieChoreographerFrame");
}
void host_post(void *host, void (*frame)(int64_t, void *), void *data) {
    assert(host == &choreographer && data && frame);
    ++posted;
    previous = ticket;
    ticket = data;
    nextFrame = frame;
}
int hostPosted(void) { return posted; }
void hostFrame(int64_t nanos, bool stale) {
    assert(nextFrame && (stale ? previous : ticket));
    nextFrame(nanos, stale ? previous : ticket);
}
