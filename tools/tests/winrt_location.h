// In-process ABI fixture. Model a collection separately from the references
// the caller owns. A failing RemoveAt deliberately leaves the entry live.
typedef struct { double latitude, longitude, altitude; } GeoPosition;
typedef struct { void **table; uint16_t id[65]; uint32_t length; } Region;
static Region regions[24];
static Region *monitored[24];
static uint32_t regionCount, nextRegion, failRemove;
static uint64_t geoRefs;

uint32_t monitoredCount(void) { return regionCount; }
void denyNextRemoval(void) { failRemove = 1; }
uint64_t outstandingGeoRefs(void) { return geoRefs; }

static uint64_t geoOut(void **out, void *object) {
    *out = object;
    ++geoRefs;
    return 0;
}
static uint64_t geoDrop(void *self) { return --geoRefs; }

static uint64_t regionId(Region *self, Handle **out) {
    return WindowsCreateString(self->id, self->length, out);
}
static void *regionTable[] = {[2] = geoDrop, [9] = regionId};

static uint64_t clearSet(void *self) { regionCount = 0; return 0; }
static uint64_t regionAt(void *self, uint32_t index, void **out) {
    if (index >= regionCount) return 0x8000000b;
    return geoOut(out, monitored[index]);
}
static uint64_t countRegions(void *self, uint32_t *out) {
    *out = regionCount;
    return 0;
}
static uint64_t removeRegion(void *self, uint32_t index) {
    if (failRemove) {
        failRemove = 0;
        return 0x80070005;
    }
    if (index >= regionCount) return 0x8000000b;
    --regionCount;
    memmove(monitored + index, monitored + index + 1, (regionCount - index) * sizeof(*monitored));
    return 0;
}
static uint64_t addRegion(void *self, Region *region) {
    if (regionCount >= 24 || !region || region->table != regionTable) return 0x80070057;
    monitored[regionCount++] = region;
    return 0;
}
static void *collectionTable[] = {
    [2] = geoDrop, [6] = regionAt, [7] = countRegions,
    [12] = removeRegion, [13] = addRegion, [15] = clearSet
};
static void **collection = collectionTable;
static uint64_t getCollection(void *self, void **out) { return geoOut(out, &collection); }
static void *monitorTable[] = {[2] = geoDrop, [7] = getCollection};
static void **monitor = monitorTable;
static uint64_t getMonitor(void *self, void **out) { return geoOut(out, &monitor); }
static void *staticsTable[] = {[2] = geoDrop, [6] = getMonitor};
static void **monitorStatics = staticsTable;

static void *shapeTable[] = {[2] = geoDrop};
static void **shape = shapeTable;
static uint64_t asShape(void *self, void *iid, void **out) {
    static const uint8_t shapeId[] = {0xaf,0xa2,0x9c,0xc9,0x29,0xc7,0xc1,0x43,0x8f,0xab,0xd6,0xde,0xc9,0x14,0xdf,0x7e};
    if (memcmp(iid, shapeId, 16)) return 0x80004002;
    return geoOut(out, &shape);
}
static void *circleTable[] = {[0] = asShape, [2] = geoDrop};
static void **circle = circleTable;
static int32_t makeCircle(void *self, GeoPosition centre, double radius, void **out) {
    if (centre.latitude != 1.0 || centre.longitude != 2.0 ||
        centre.altitude != 0.0 || radius != 150.0) return -1;
    return (int32_t)geoOut(out, &circle);
}
static void *circleFactoryTable[] = {[2] = geoDrop, [6] = makeCircle};
static void **circleFactory = circleFactoryTable;
static int32_t makeRegion(void *self, Handle *id, void *area, uint32_t directions, uint8_t once, void **out) {
    if (area != &shape || !id || !id->size || id->size > 64 || directions != 1 || once || nextRegion >= 24) return -1;
    Region *entry = &regions[nextRegion++];
    entry->table = regionTable;
    entry->length = id->size;
    memcpy(entry->id, id->data, id->size * 2);
    return (int32_t)geoOut(out, entry);
}
static void *regionFactoryTable[] = {[2] = geoDrop, [7] = makeRegion};
static void **regionFactory = regionFactoryTable;

static int32_t geoFactory(Handle *name, void *iid, void **out) {
    static const uint8_t monitorId[] = {0xcf,0x2f,0xd3,0x2d,0x75,0x7e,0x99,0x48,0xac,0xe3,0x2b,0xd0,0xa6,0x5c,0xce,0x06};
    static const uint8_t circleId[] = {0x1f,0x53,0xd6,0xaf,0xb1,0x72,0x7d,0x4f,0x87,0xcc,0x4e,0xd4,0xc9,0x84,0x9c,0x05};
    static const uint8_t regionId[] = {0x4b,0x62,0x1f,0x84,0x5f,0x32,0x90,0x4b,0xbc,0xa7,0x2b,0x80,0x22,0xa9,0x37,0x96};
    if (same(name, "Windows.Devices.Geolocation.Geofencing.GeofenceMonitor") && !memcmp(iid, monitorId, 16))
        return (int32_t)geoOut(out, &monitorStatics);
    if (same(name, "Windows.Devices.Geolocation.Geocircle") && !memcmp(iid, circleId, 16))
        return (int32_t)geoOut(out, &circleFactory);
    if (same(name, "Windows.Devices.Geolocation.Geofencing.Geofence") && !memcmp(iid, regionId, 16))
        return (int32_t)geoOut(out, &regionFactory);
    if (same(name, "Windows.Devices.Geolocation.Geofencing.GeofenceMonitor")) return -11;
    if (same(name, "Windows.Devices.Geolocation.Geocircle")) return -12;
    if (same(name, "Windows.Devices.Geolocation.Geofencing.Geofence")) return -13;
    return -14;
}
