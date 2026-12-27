// The class activation handle is intentionally distinct from its typed
// interface. Native references are counted separately from Teyra allocations.
static uint64_t btRefs, btStarts, btStops, btAppends;
static uint32_t btError, btState, btCompany, btLength, btProperties, btOption;
static uint8_t btBytes[4096];

uint64_t bluetoothRefs(void) { return btRefs; }
uint64_t bluetoothStarts(void) { return btStarts; }
uint64_t bluetoothStops(void) { return btStops; }
uint64_t bluetoothAppends(void) { return btAppends; }
uint32_t bluetoothOption(void) { return btOption; }
void bluetoothError(uint32_t error) { btError = error; }
void bluetoothStatus(uint32_t status) { btState = status; }
void bluetoothProperties(uint32_t properties) { btProperties = properties; }

static uint64_t btKeep(void **out, void *interface) {
    *out = interface;
    ++btRefs;
    return 0;
}
static uint64_t btDrop(void *self) {
    if (!btRefs) abort();
    return --btRefs;
}
static uint64_t btLengthGet(void *self, uint32_t *out) {
    *out = btError == 6 ? UINT32_MAX : btLength;
    return 0;
}
static uint64_t btLengthSet(void *self, uint32_t length) {
    if (btError == 4 || length > sizeof(btBytes)) return 0x80070057;
    btLength = length;
    return 0;
}
static uint64_t btRaw(void *self, void **out) {
    *out = btError == 3 ? NULL : btBytes;
    return 0;
}
static void *btAccessSlots[] = {[2] = btDrop, [3] = btRaw};
static void **btAccess = btAccessSlots;
static uint64_t btBufferQuery(void *self, void *iid, void **out) {
    const uint8_t accessId[] = {0xef,0x0f,0x5a,0x90,0x53,0xbc,0xdf,0x11,0x8c,0x49,0x00,0x1e,0x4f,0xc6,0x86,0xda};
    if (memcmp(iid, accessId, 16)) return 0x80004002;
    return btKeep(out, &btAccess);
}
static void *btBufferSlots[] = {[0] = btBufferQuery, [2] = btDrop, [7] = btLengthGet, [8] = btLengthSet};
static void **btBuffer = btBufferSlots;
static uint64_t btCreate(void *self, uint32_t capacity, void **out) {
    if (!capacity || capacity > sizeof(btBytes)) return 0x80070057;
    btLength = 0;
    return btKeep(out, &btBuffer);
}
static void *btFactorySlots[] = {[2] = btDrop, [6] = btCreate};
static void **btFactory = btFactorySlots;

static uint64_t btBegin(void *self) {
    if (btError == 1) return 0x80004005;
    ++btStarts;
    btState = 1;
    return 0;
}
static uint64_t btEnd(void *self) {
    ++btStops;
    btState = 4;
    return btError == 2 ? 0x80004005 : 0;
}
static uint64_t btStatus(void *self, uint32_t *out) {
    *out = btState;
    return 0;
}
static uint64_t btCompanySet(void *self, uint16_t company) {
    btCompany = company;
    return 0;
}
static uint64_t btDataSet(void *self, void *buffer) {
    return buffer == &btBuffer ? 0 : 0x80070057;
}
static void *btDataSlots[] = {[2] = btDrop, [7] = btCompanySet, [9] = btDataSet};
static void **btData = btDataSlots;
static uint64_t btAppend(void *self, void *value) {
    if (value != &btData || btCompany != 0xabcd || btLength != 3 ||
        memcmp(btBytes, "\x00\x80\xff", 3) || btError == 5) return 0x80070057;
    ++btAppends;
    return 0;
}
static void *btListSlots[] = {[2] = btDrop, [13] = btAppend};
static void **btList = btListSlots;
static uint64_t btListGet(void *self, void **out) { return btKeep(out, &btList); }
static void *btAdSlots[] = {[2] = btDrop, [11] = btListGet};
static void **btAd = btAdSlots;
static uint64_t btAdGet(void *self, void **out) { return btKeep(out, &btAd); }
static uint64_t btPublish(void *self) {
    uint64_t code = btBegin(self);
    if (!code) btState = 2;
    return code;
}
static void *btPublisherSlots[] = {[2] = btDrop, [6] = btStatus, [7] = btAdGet, [8] = btPublish, [9] = btEnd};
static void **btPublisher = btPublisherSlots;
static void *btWatcherSlots[] = {[2] = btDrop, [10] = btStatus, [17] = btBegin, [18] = btEnd};
static void **btWatcher = btWatcherSlots;

struct BtInspectable { void **slots; uint8_t iid[16]; void *typed; };
static uint64_t btTyped(struct BtInspectable *self, void *iid, void **out) {
    if (memcmp(iid, self->iid, 16)) return 0x80004002;
    return btKeep(out, self->typed);
}
static void *btSlots[] = {[0] = btTyped, [2] = btDrop};
static struct BtInspectable btWatchHandle = {
    btSlots, {0x6f,0x33,0xac,0xa6,0xd3,0xf3,0x97,0x42,0x8d,0x6c,0xc8,0x1e,0xa6,0x62,0x3f,0x40}, &btWatcher
};
static struct BtInspectable btPublishHandle = {
    btSlots, {0xf9,0x20,0xe8,0xcd,0xfa,0xd9,0xd6,0x43,0xa2,0x64,0xdd,0xd8,0xb7,0xda,0x8b,0x78}, &btPublisher
};
static struct BtInspectable btDataHandle = {
    btSlots, {0x18,0xba,0x2d,0x91,0x63,0x69,0x33,0x45,0xb0,0x61,0x46,0x94,0xda,0xfb,0x34,0xe5}, &btData
};
int32_t RoActivateInstance(Handle *name, void **out) {
    if (!initCount) return -1;
    if (same(name, "Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher"))
        return btKeep(out, &btWatchHandle);
    if (same(name, "Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementPublisher"))
        return btKeep(out, &btPublishHandle);
    if (same(name, "Windows.Devices.Bluetooth.Advertisement.BluetoothLEManufacturerData"))
        return btKeep(out, &btDataHandle);
    return -1;
}

// GattCommunicationStatus is an in-line enum. Only the read operation
// returns an interface, and the device has its own independent lifetime.
static uint64_t btAsync(void **out, void *job, uint32_t stallCode) {
    state = btError == stallCode ? 0 : 1;
    elapsed = 0;
    return btKeep(out, job);
}
static uint64_t btWriteStatus(void *self, int32_t *out) {
    *out = btError == 7 ? 3 : 0;
    return 0;
}
static void *btWriteSlots[] = {[0] = query, [2] = btDrop, [8] = btWriteStatus};
static void **btWriteJob = btWriteSlots;
static uint64_t btWrite(void *self, void *buffer, uint32_t option, void **out) {
    btOption = option;
    if (buffer != &btBuffer || !btLength) return 0x80070057;
    return btAsync(out, &btWriteJob, 8);
}
static uint64_t btReadStatus(void *self, int32_t *out) {
    *out = btError == 9 ? 1 : 0;
    return 0;
}
static uint64_t btReadBuffer(void *self, void **out) { return btKeep(out, &btBuffer); }
static void *btResultSlots[] = {[2] = btDrop, [6] = btReadStatus, [7] = btReadBuffer};
static void **btResult = btResultSlots;
static uint64_t btReadValue(void *self, void **out) { return btKeep(out, &btResult); }
static void *btReadSlots[] = {[0] = query, [2] = btDrop, [8] = btReadValue};
static void **btReadJob = btReadSlots;
static uint64_t btRead(void *self, void **out) { return btAsync(out, &btReadJob, 10); }
static uint64_t btGetProps(void *self, uint32_t *out) {
    *out = btProperties;
    return 0;
}
static const uint8_t btServiceId[] = {0x0f,0x18,0,0,0,0,0,0x10,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};
static const uint8_t btCharId[] = {0x19,0x2a,0,0,0,0,0,0x10,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};
static uint64_t btGetCharId(void *self, void *out) {
    memcpy(out, btCharId, 16);
    return btError == 11 ? 0x80004005 : 0;
}
static void *btCharSlots[] = {[2] = btDrop, [7] = btGetProps, [11] = btGetCharId, [14] = btRead, [17] = btWrite};
static void **btChar = btCharSlots;
static uint64_t btCharAt(void *self, uint32_t i, void **out) {
    return i == 0 ? btKeep(out, &btChar) : 0x8000000b;
}
static uint64_t btCount(void *self, uint32_t *out) { *out = 1; return 0; }
static void *btCharsSlots[] = {[2] = btDrop, [6] = btCharAt, [7] = btCount};
static void **btChars = btCharsSlots;
#if defined(__aarch64__)
static uint64_t btGetChars(void *self, uint64_t low, uint64_t high, void **out) {
    const uint64_t id[] = { low, high };
#else
static uint64_t btGetChars(void *self, void *id, void **out) {
#endif
    return memcmp(id, btCharId, 16) ? 0x80070057 : btKeep(out, &btChars);
}
static uint64_t btGetServiceId(void *self, void *out) {
    memcpy(out, btServiceId, 16);
    return btError == 12 ? 0x80004005 : 0;
}
static void *btServiceSlots[] = {[2] = btDrop, [6] = btGetChars, [9] = btGetServiceId};
static void **btService = btServiceSlots;
static uint64_t btServiceAt(void *self, uint32_t i, void **out) {
    return i == 0 ? btKeep(out, &btService) : 0x8000000b;
}
static void *btServicesSlots[] = {[2] = btDrop, [6] = btServiceAt, [7] = btCount};
static void **btServices = btServicesSlots;
static uint64_t btGetServices(void *self, void **out) { return btKeep(out, &btServices); }
static void *btDeviceSlots[] = {[2] = btDrop, [8] = btGetServices};
static void **btDevice = btDeviceSlots;
static uint64_t btGetDevice(void *self, void **out) { return btKeep(out, &btDevice); }
static void *btDeviceJobSlots[] = {[0] = query, [2] = btDrop, [8] = btGetDevice};
static void **btDeviceJob = btDeviceJobSlots;
static uint64_t btFromAddress(void *self, uint64_t address, void **out) {
    if (address != 0x1234567890ab) return 0x80070057;
    return btAsync(out, &btDeviceJob, 13);
}
static void *btStaticSlots[] = {[2] = btDrop, [7] = btFromAddress};
static void **btStatic = btStaticSlots;

static int32_t bluetoothFactory(Handle *name, void *iid, void **out) {
    const uint8_t bufferId[] = {0x4d,0x91,0xaf,0x71,0x0f,0xc1,0x4b,0x48,0xbc,0x50,0x14,0xbc,0x62,0x3b,0x3a,0x27};
    const uint8_t deviceId[] = {0x19,0x1a,0xcf,0xc8,0xb6,0xf0,0xf0,0x4b,0x86,0x89,0x41,0x30,0x3d,0xe2,0xd9,0xf4};
    if (same(name, "Windows.Storage.Streams.Buffer") && !memcmp(iid, bufferId, 16))
        return btKeep(out, &btFactory);
    if (same(name, "Windows.Devices.Bluetooth.BluetoothLEDevice") && !memcmp(iid, deviceId, 16))
        return btKeep(out, &btStatic);
    if (same(name, "Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher")
        && !memcmp(iid, activationId, 16)) return btKeep(out, &btWatchHandle);
    return -1;
}
