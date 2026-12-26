// ABI fixtures for a macOS CI host. The operation and IAsyncInfo deliberately
// have separate method tables. Slot 8 means something different on each.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t size;
    uint16_t data[];
} Handle;

static uint16_t empty[] = {0};

int32_t WindowsCreateString(const uint16_t *text, uint32_t length, Handle **out) {
    *out = NULL;
    if (!length) return 0;
    if (!text || length > 1048576 || text[length]) return -1;
    Handle *s = calloc(1, sizeof(*s) + sizeof(uint16_t) * (length + 1));
    if (!s) return -1;
    s->size = length;
    memcpy(s->data, text, length * 2);
    *out = s;
    return 0;
}

int32_t WindowsDeleteString(Handle *h) {
    free(h);
    return 0;
}

const uint16_t *WindowsGetStringRawBuffer(Handle *h, uint32_t *out) {
    *out = h ? h->size : 0;
    return h ? h->data : empty;
}

static uint64_t elapsed, refs, state, closes;

uint64_t clockNanos(void) { return elapsed; }
void Sleep(uint32_t ms) { elapsed += (uint64_t)ms * 16000000; }
int32_t RoInitialize(int32_t kind) { return 0; }
void RoUninitialize(void) {}
int32_t RoGetActivationFactory(void *p, void *iid, void **out) { return -1; }

static uint64_t drop(uint64_t self) { return --refs; }
static uint64_t status(uint64_t self, uint64_t out) {
    *(uint32_t *)out = (uint32_t)state;
    return 0;
}
static uint64_t error(uint64_t self, uint64_t out) {
    *(int32_t *)out = -7;
    return 0;
}
static uint64_t cancel(uint64_t self) {
    state = 2;
    return 0;
}
static uint64_t closeInfo(uint64_t self) {
    ++closes;
    return 0;
}
static uint64_t result(uint64_t self, uint64_t out) {
    *(int32_t *)out = -42;
    return 0;
}
static void *infoTable[] = {
    [2] = drop, [7] = status, [8] = error, [9] = cancel, [10] = closeInfo
};
static void **info = infoTable;
static uint64_t query(uint64_t self, uint64_t iid, uint64_t out) {
    static const uint8_t asyncId[16] = {[0] = 0x36, [8] = 0xc0, [15] = 0x46};
    if (memcmp((const void *)iid, asyncId, 16)) return 0x80004002;
    *(void **)out = &info;
    ++refs;
    return 0;
}
static void *operationTable[] = {[0] = query, [2] = drop, [8] = result};
static void **operation = operationTable;
void *makeOperation(uint32_t initial) {
    if (refs) return NULL;
    refs = 1;
    state = initial;
    elapsed = closes = 0;
    return &operation;
}
uint64_t liveRefs(void) { return refs; }
uint64_t closeCount(void) { return closes; }
