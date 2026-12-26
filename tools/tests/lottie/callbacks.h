#include <assert.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static int image;
static int activeLibraries;
void *host_open(const char *name, int flags) {
    assert(flags == 2);
    ++activeLibraries;
    return &image;
}
int host_close(void *handle) {
    assert(handle == &image && activeLibraries > 0);
    --activeLibraries;
    return 0;
}
static void *callback(void *handle, const char *name, const char *expected) {
    assert(activeLibraries && handle == &image && strcmp(name, expected) == 0);
    return dlsym(RTLD_DEFAULT, name);
}
int hostLibraries(void) { return activeLibraries; }
