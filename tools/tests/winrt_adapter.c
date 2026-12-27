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

// A toast manager has a different vtable from a toast notifier. The default
// interface of the activated document is distinct from IXmlDocumentIO.
static uint64_t initCount, toastRefs, visible, shown;
int32_t RoInitialize(int32_t kind) { return initCount++ ? 1 : 0; }
void RoUninitialize(void) { --initCount; }
uint64_t initializedApartments(void) { return initCount; }
uint64_t outstandingToastRefs(void) { return toastRefs; }
uint64_t visibleToasts(void) { return visible; }
uint64_t toastCalls(void) { return shown; }
static uint32_t threadId = 1;
uint32_t GetCurrentThreadId(void) { return threadId; }
void useThread(uint32_t id) { threadId = id; }
void *GetCommandLineW(void) { return NULL; }
void *CommandLineToArgvW(void *cmd, int *count) { return NULL; }
void *LocalFree(void *data) { return NULL; }

static int same(Handle *value, const char *text) {
    if (!value || value->size != strlen(text)) return 0;
    for (uint32_t i = 0; i < value->size; ++i) {
        if (value->data[i] != (uint8_t)text[i]) return 0;
    }
    return 1;
}
static const uint8_t activationId[16] = { [0] = 0x35, [8] = 0xc0, [15] = 0x46 };
static const uint8_t documentId[] = {0x06,0xa5,0xf3,0xf7,0x87,0x1e,0xd6,0x42,0xbc,0xfb,0xb8,0xc8,0x09,0xfa,0x54,0x94};
static const uint8_t ioId[] = {0x4e,0xe7,0xd0,0x6c,0x65,0xee,0x89,0x44,0x9e,0xbf,0xca,0x43,0xe8,0x7b,0xa6,0x37};
static const uint8_t managerId[] = {0x3f,0x10,0xac,0x50,0x35,0xd2,0x98,0x45,0xbb,0xef,0x98,0xfe,0x4d,0x1a,0x3a,0xd4};
static const uint8_t toastId[] = {0x20,0x4b,0x12,0x04,0xc6,0x82,0x29,0x42,0xb1,0x09,0xfd,0x9e,0xd4,0x66,0x2b,0x53};

static uint64_t retain(void **out, void *object) {
    *out = object;
    ++toastRefs;
    return 0;
}
static uint64_t releaseInterface(void *self) { return --toastRefs; }

static int loaded;
static uint64_t loadXml(void *self, Handle *xml) {
    loaded = same(xml, "<toast/>");
    return loaded ? 0 : 0x80070057;
}
static void *ioSlots[] = {[2] = releaseInterface, [6] = loadXml};
static void **io = ioSlots;
static void *docSlots[] = {[2] = releaseInterface};
static void **document = docSlots;
static uint64_t queryDocument(void *self, const void *iid, void **out) {
    if (!memcmp(iid, ioId, 16)) return retain(out, &io);
    if (!memcmp(iid, documentId, 16)) return retain(out, &document);
    return 0x80004002;
}
static void *inspectableSlots[] = {[0] = queryDocument, [2] = releaseInterface};
static void **instance = inspectableSlots;
static uint64_t activate(void *self, void **out) {
    loaded = 0;
    return retain(out, &instance);
}
static uint64_t queryFactory(void *self, const void *iid, void **out) {
    if (memcmp(iid, activationId, 16)) return 0x80004002;
    return retain(out, self);
}
static void *activationSlots[] = {[0] = queryFactory, [2] = releaseInterface, [6] = activate};
static void **activation = activationSlots;

typedef struct { void **table; int displayed; } Toast;
static uint64_t releaseToast(Toast *self) {
    free(self);
    return --toastRefs;
}
static void *toastSlots[] = {[2] = releaseToast};
static uint64_t createToast(void *self, void *node, void **out) {
    if (node != &document || !loaded) return 0x80070057;
    Toast *toast = calloc(1, sizeof(Toast));
    if (!toast) return 0x8007000e;
    toast->table = toastSlots;
    return retain(out, toast);
}
static void *factorySlots[] = {[2] = releaseInterface, [6] = createToast};
static void **toastFactory = factorySlots;
static uint64_t show(void *self, Toast *toast) {
    if (toast->displayed) return 0x80070057;
    toast->displayed = 1;
    ++visible;
    ++shown;
    return 0;
}
static uint64_t hide(void *self, Toast *toast) {
    if (!toast->displayed) return 0x80070057;
    toast->displayed = 0;
    --visible;
    return 0;
}
static void *notifierSlots[] = {[2] = releaseInterface, [6] = show, [7] = hide};
static void **notifier = notifierSlots;
static uint64_t notifierForId(void *self, Handle *name, void **out) {
    if (!same(name, "Teyra.Demo")) return 0x80070057;
    return retain(out, &notifier);
}
static void *managerSlots[9] = {[2] = releaseInterface, [7] = notifierForId};
static void **manager = managerSlots;

#include "winrt_location.h"
#include "winrt_nearby.h"

int32_t RoGetActivationFactory(Handle *name, void *iid, void **out) {
    if (!initCount) return -1;
    if (same(name, "Windows.UI.Notifications.ToastNotificationManager") && !memcmp(iid, managerId, 16))
        return retain(out, &manager);
    if (same(name, "Windows.UI.Notifications.ToastNotification") && !memcmp(iid, toastId, 16))
        return retain(out, &toastFactory);
    if (same(name, "Windows.Data.Xml.Dom.XmlDocument") && !memcmp(iid, activationId, 16))
        return retain(out, &activation);
    if (same(name, "Windows.Storage.Streams.Buffer") ||
        same(name, "Windows.Devices.Bluetooth.BluetoothLEDevice") ||
        same(name, "Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher"))
        return bluetoothFactory(name, iid, out);
    return geoFactory(name, iid, out);
}

// IVectorView<T> inherits six slots from IInspectable. GetAt precedes Size.
static uint64_t viewItem(void *self, uintptr_t index, void **out) {
    if (index != 0 || !out) return 0x8000000b;
    return retain(out, &notifier);
}
static uint64_t viewSize(void *self, uint32_t *out) {
    if (!out) return 0x80070057;
    *out = 1;
    return 0;
}
static uint64_t hugeSize(void *self, uint32_t *out) {
    *out = UINT32_MAX;
    return 0;
}
static void *viewSlots[] = {[2] = releaseInterface, [6] = viewItem, [7] = viewSize};
static void *hugeSlots[] = {[2] = releaseInterface, [6] = viewItem, [7] = hugeSize};
static void **view = viewSlots, **hugeView = hugeSlots;
void *makeVector(int huge) {
    ++toastRefs;
    return huge ? &hugeView : &view;
}
