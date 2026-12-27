
import {
    windowsBleAdvertisementPublisherStart,
    windowsBleAdvertisementStart,
    windowsBleManufacturerStart,
    windowsGattOpen,
    windowsGattRead,
    windowsGattWrite
} from "./nearby";
import { sleep } from "std/tasks";

import native fn btRefs(): u64 from "provider" as "bluetoothRefs";
import native fn btStarts(): u64 from "provider" as "bluetoothStarts";
import native fn btStops(): u64 from "provider" as "bluetoothStops";
import native fn btAppends(): u64 from "provider" as "bluetoothAppends";
import native fn btOption(): u32 from "provider" as "bluetoothOption";
import native fn btError(error: u32): void from "provider" as "bluetoothError";
import native fn btStatus(status: u32): void from "provider" as "bluetoothStatus";
import native fn btProperties(properties: u32): void from "provider" as "bluetoothProperties";

const address = u64(0x1234567890ab);
const batteryService = "0000180f-0000-1000-8000-00805f9b34fb";
const batteryValue = "00002A19-0000-1000-8000-00805F9B34FB";

test "a failing service UUID getter releases the service, device, vector and factory" {
    roInitialize()?;
    defer { roUninitialize(); }
    unsafe btError(12);
    expect(windowsGattOpen(address, batteryService, batteryValue, 100)).toBeErr();
    unsafe btError(0);
    expect(unsafe references()).toBe(u64(0));
    expect(unsafe btRefs()).toBe(u64(0));
}

test "a BLE watcher starts on its own interface and stops exactly once" {
    roInitialize()?;
    defer { roUninitialize(); }
    const starts = unsafe btStarts();
    const stops = unsafe btStops();
    expect(windowsBleAdvertisementStart(99)).toBeErr();
    const watcher = windowsBleAdvertisementStart(1000)?;
    expect(unsafe btStarts()).toBe(starts + 1);
    expect(watcher.active()).toBeTrue();
    expect(watcher.close()?).toBeTrue();
    expect(watcher.close()?).toBeFalse();
    expect(watcher.active()).toBeFalse();
    expect(unsafe btStops()).toBe(stops + 1);
    expect(unsafe btRefs()).toBe(u64(0));
}

test "a watcher expires without polling even if its handle is still retained" {
    roInitialize()?;
    defer { roUninitialize(); }
    const stops = unsafe btStops();
    const watcher = windowsBleAdvertisementStart(100)?;
    await sleep(140);
    expect(unsafe btStops()).toBe(stops + 1);
    expect(unsafe btRefs()).toBe(u64(0));
    expect(watcher.active()).toBeFalse();
    expect(watcher.close()?).toBeFalse();
}

test "Bluetooth advertisement failures still release the owner exactly once" {
    roInitialize()?;
    defer { roUninitialize(); }
    unsafe btError(1);
    expect(windowsBleAdvertisementStart(1000)).toBeErr();
    expect(unsafe btRefs()).toBe(u64(0));
    unsafe btError(2);
    const watcher = windowsBleAdvertisementStart(1000)?;
    expect(watcher.close()).toBeErr();
    expect(watcher.close()?).toBeFalse();
    unsafe btError(0);
    expect(unsafe btRefs()).toBe(u64(0));
}

test "manufacturer data preserves the company ID and raw bytes, with real publisher status" {
    roInitialize()?;
    defer { roUninitialize(); }
    const payload = [u8(0), u8(128), u8(255)];
    const starts = unsafe btStarts();
    const appends = unsafe btAppends();
    expect(windowsBleAdvertisementPublisherStart("Demo", 1000)).toBeErr();
    expect(windowsBleManufacturerStart(-1, &payload, 1000)).toBeErr();
    expect(windowsBleManufacturerStart(65536, &payload, 1000)).toBeErr();
    expect(windowsBleManufacturerStart(43981, &payload, 60001)).toBeErr();
    expect(unsafe btStarts()).toBe(starts);
    const publisher = windowsBleManufacturerStart(43981, &payload, 1000)?;
    expect(unsafe btAppends()).toBe(appends + 1);
    expect(unsafe btStarts()).toBe(starts + 1);
    expect(publisher.active()).toBeTrue();
    unsafe btStatus(1);
    expect(publisher.active()).toBeFalse();
    unsafe btStatus(2);
    expect(publisher.active()).toBeTrue();
    expect(publisher.close()?).toBeTrue();
    expect(unsafe btRefs()).toBe(u64(0));
    const aborted = windowsBleManufacturerStart(43981, &payload, 1000)?;
    unsafe btStatus(5);
    expect(aborted.active()).toBeFalse();
    expect(aborted.close()?).toBeFalse();
    expect(unsafe btRefs()).toBe(u64(0));
}

test "buffer, SetLength and Append failures leave no active publisher or temporary interfaces" {
    roInitialize()?;
    defer { roUninitialize(); }
    const payload = [u8(0), u8(128), u8(255)];
    const starts = unsafe btStarts();
    for (let failure = 3; failure <= 5; failure += 1) {
        unsafe btError(u32(failure));
        expect(windowsBleManufacturerStart(43981, &payload, 1000)).toBeErr();
        expect(unsafe btRefs()).toBe(u64(0));
    }
    unsafe btError(0);
    expect(unsafe btStarts()).toBe(starts);
}

test "GATT writes read the inline status and account only for successful transfers" {
    roInitialize()?;
    defer { roUninitialize(); }
    const session = windowsGattOpen(address, batteryService, batteryValue, 100)?;
    expect(unsafe btRefs()).toBe(u64(3));
    const payload = [u8(42), u8(0), u8(255)];
    unsafe btProperties(12);
    expect(session.write(&payload)?).toBe(3);
    expect(unsafe btOption()).toBe(u32(0));
    expect(session.read(2)?).toBe([u8(42), u8(0)]);
    expect(unsafe btRefs()).toBe(u64(3));
    unsafe btProperties(4);
    unsafe btError(7);
    expect(session.write(&payload)).toBeErr();
    expect(unsafe btOption()).toBe(u32(1));
    unsafe btProperties(2);
    unsafe btError(0);
    expect(session.write(&payload)).toBeErr();
    expect(session.transferred()).toBe(u64(5));
    expect(session.close()?).toBeTrue();
    expect(session.close()?).toBeFalse();
    expect(session.read(1)).toBeErr();
    expect(session.write(&payload)).toBeErr();
    expect(unsafe references()).toBe(u64(0));
    expect(unsafe btRefs()).toBe(u64(0));
}

test "native GATT timeouts, size errors and UUID failures unwind every acquired interface" {
    roInitialize()?;
    defer { roUninitialize(); }
    const payload = [u8(1)];
    unsafe btProperties(8);
    for (let error = 11; error <= 13; error += 1) {
        unsafe btError(u32(error));
        expect(windowsGattOpen(address, batteryService, batteryValue, 100)).toBeErr();
        expect(unsafe btRefs()).toBe(u64(0));
    }
    expect(unsafe elapsed()).toBe(u64(112000000));
    unsafe btError(0);
    const session = windowsGattOpen(address, batteryService, batteryValue, 100)?;
    unsafe btError(8);
    expect(session.write(&payload)).toBeErr();
    expect(unsafe elapsed()).toBe(u64(112000000));
    unsafe btError(10);
    expect(session.read(1)).toBeErr();
    expect(unsafe elapsed()).toBe(u64(112000000));
    unsafe btError(9);
    expect(session.read(1)).toBeErr();
    unsafe btError(6);
    expect(session.read(1)).toBeErr();
    unsafe btError(0);
    expect(session.transferred()).toBe(u64(0));
    expect(session.close()?).toBeTrue();
    expect(unsafe references()).toBe(u64(0));
    expect(unsafe btRefs()).toBe(u64(0));
}

test "GATT convenience APIs accept six octets and reject ambiguous or oversized addresses" {
    roInitialize()?;
    defer { roUninitialize(); }
    unsafe btProperties(8);
    const payload = [u8(16), u8(32)];
    expect(windowsGattWrite("12:34:56:78:90:ab", batteryService, batteryValue, &payload)?).toBe(2);
    expect(windowsGattRead("12-34-56-78-90-AB", batteryService, batteryValue, 8)?).toBe(payload);
    expect(windowsGattRead("1234567890AB", batteryService, batteryValue, 8)?).toBe(payload);
    expect(windowsGattRead("12-34:56:78:90:ab", batteryService, batteryValue, 8)).toBeErr();
    expect(windowsGattRead("01234567890ab", batteryService, batteryValue, 8)).toBeErr();
    expect(windowsGattRead("12::34567890ab", batteryService, batteryValue, 8)).toBeErr();
    expect(windowsGattOpen(u64(0), batteryService, batteryValue, 100)).toBeErr();
    expect(windowsGattOpen(u64(0x1000000000000), batteryService, batteryValue, 100)).toBeErr();
    expect(unsafe btRefs()).toBe(u64(0));
}
