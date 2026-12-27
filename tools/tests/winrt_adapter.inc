
import { Pointer } from "std/ffi";
import { adoptCom } from "std/interop/foreign";
import { adoptAsync } from "./winrt";
import native fn operation(initial: u32): Pointer from "provider" as "makeOperation";
import native fn elapsed(): u64 from "provider" as "clockNanos";
import native fn references(): u64 from "provider" as "liveRefs";
import native fn closeCount(): u64 from "provider" as "closeCount";

test "WinRT waits measure elapsed time and leave cancellation to the selected policy" {
    const job = adoptAsync((unsafe adoptCom(unsafe operation(0)))?);
    expect(job.wait(0)).toBeErr();
    expect(unsafe elapsed()).toBe(u64(0));
    expect(job.wait(5)).toBeErr();
    expect(unsafe elapsed()).toBe(u64(16000000));
    expect(job.status()?).toBe(WinRtAsyncStatus.Started);
    expect(job.waitForCompletion(5)).toBeErr();
    expect(job.status()?).toBe(WinRtAsyncStatus.Canceled);
    job.close()?;
    expect(unsafe closeCount()).toBe(u64(1));
    expect(unsafe references()).toBe(u64(1));
    job.object().release()?;
    expect(unsafe references()).toBe(u64(0));
}

test "GetResults and ErrorCode use distinct interfaces" {
    const job = adoptAsync((unsafe adoptCom(unsafe operation(1)))?);
    job.waitForCompletion(0)?;
    expect(job.completed()?).toBeTrue();
    expect(job.resultI32()?).toBe(i32(-42));
    expect(job.errorCode()?).toBe(i32(-7));
    job.close()?;
    job.object().release()?;
    expect(unsafe references()).toBe(u64(0));
}

import { installWindowsNativeNotificationAdapter, windowsNotificationNativeAvailability } from "./toast";
import native fn useThread(id: u32): void from "provider";
import native fn apartments(): u64 from "provider" as "initializedApartments";
import native fn toastRefs(): u64 from "provider" as "outstandingToastRefs";
import native fn displayed(): u64 from "provider" as "visibleToasts";
import native fn calls(): u64 from "provider" as "toastCalls";

test "Toast XML loads through the document interface and hide receives the original toast" {
    const available = windowsNotificationNativeAvailability();
    expect(available.xmlDocument).toBeTrue();
    expect(unsafe apartments()).toBe(u64(0));
    expect(unsafe toastRefs()).toBe(u64(0));
    const adapter = installWindowsNativeNotificationAdapter("Teyra.Demo")?;
    expect(adapter.show("<toast/>", "a")?).toBe(u64(1));
    unsafe useThread(2);
    expect(adapter.withdraw("a")).toBeErr();
    expect(adapter.show("<toast/>", "alien")).toBeErr();
    expect(adapter.close()).toBeErr();
    unsafe useThread(1);
    expect(adapter.show("<bad>", "a")).toBeErr();
    expect(unsafe toastRefs()).toBe(u64(1));
    expect(unsafe displayed()).toBe(u64(1));
    expect(adapter.show("<toast/>", "a")?).toBe(u64(2));
    expect(unsafe displayed()).toBe(u64(1));
    expect(adapter.activeCount()).toBe(1);
    expect(adapter.withdraw("a")?).toBeTrue();
    expect(adapter.withdraw("a")?).toBeFalse();
    expect(unsafe displayed()).toBe(u64(0));
    expect(unsafe toastRefs()).toBe(u64(0));
    expect(adapter.show("<toast/>", "b")?).toBe(u64(3));
    expect(adapter.close()).toBeOk();
    expect(adapter.close()).toBeOk();
    expect(adapter.show("<toast/>", "c")).toBeErr();
    expect(unsafe calls()).toBe(u64(3));
    expect(unsafe toastRefs()).toBe(u64(0));
    expect(unsafe apartments()).toBe(u64(0));
}

import { Geofence } from "std/system/location";
import { windowsLocationAdapter, windowsGeofenceRemove, windowsGeofenceRestore } from "./location";
import { roInitialize, roUninitialize } from "./winrt";
import native fn monitoredCount(): u32 from "provider" as "monitoredCount";
import native fn denyNextRemoval(): void from "provider" as "denyNextRemoval";
import native fn geoRefs(): u64 from "provider" as "outstandingGeoRefs";

fn office(id: string): Geofence => new Geofence {
    id: id, latitude: 1.0, longitude: 2.0, radiusMeters: 150.0,
    notifyOnEntry: true, notifyOnExit: false
};

test "the Windows location port removes only the fence owned by its token" {
    roInitialize()?;
    defer { roUninitialize(); }
    const adapter = windowsLocationAdapter()?;
    const port = adapter.port();
    const north = office("north");
    const south = office("south");
    const first = port.monitor(&north)?;
    const second = port.monitor(&south)?;
    expect(unsafe monitoredCount()).toBe(u32(2));
    expect(second != first).toBeTrue();
    expect(port.stopMonitoring(u64(0))).toBeErr();
    unsafe denyNextRemoval();
    expect(port.stopMonitoring(second)).toBeErr();
    expect(unsafe monitoredCount()).toBe(u32(2));
    adapter.port().stopMonitoring(second)?;
    expect(unsafe monitoredCount()).toBe(u32(1));
    expect(port.stopMonitoring(second)).toBeErr();
    expect(windowsGeofenceRemove("south")?).toBeFalse();
    port.stopMonitoring(first)?;
    expect(unsafe monitoredCount()).toBe(u32(0));
    expect(unsafe geoRefs()).toBe(u64(0));
}

test "invalid geofence input cannot clear the Windows collection" {
    roInitialize()?;
    defer { roUninitialize(); }
    const initial = [office("registered")];
    expect(windowsGeofenceRestore(&initial)?).toBe(1);
    const repeated = [office("a"), office("a")];
    expect(windowsGeofenceRestore(&repeated)).toBeErr();
    expect(unsafe monitoredCount()).toBe(u32(1));
    expect(windowsGeofenceRemove("registered")?).toBeTrue();
    expect(unsafe geoRefs()).toBe(u64(0));
}

test "replacing Windows geofences cannot transfer an old token to another ID" {
    roInitialize()?;
    defer { roUninitialize(); }
    let adapter = windowsLocationAdapter()?;
    const port = adapter.port();
    const original = office("first");
    const retained = office("南");
    const first = port.monitor(&original)?;
    const second = port.monitor(&retained)?;
    expect(port.monitor(&original)).toBeErr();
    const replacement = [office("third"), retained];
    expect(adapter.restoreFences(&replacement)?).toBe(2);
    expect(port.stopMonitoring(first)).toBeErr();
    port.stopMonitoring(second)?;
    expect(unsafe monitoredCount()).toBe(u32(1));
    expect(windowsGeofenceRemove("third")?).toBeTrue();
    expect(unsafe geoRefs()).toBe(u64(0));
}

import { winmdVectorAt, winmdVectorSize } from "./iids";
import native fn makeVector(huge: int): Pointer from "provider";

test "WinRT vectors use the GetAt and Size slots with the correct argument counts" {
    const vector = (unsafe adoptCom(unsafe makeVector(0)))?;
    const first = winmdVectorAt(&vector, 0)?;
    expect(winmdVectorSize(&vector)?).toBe(1);
    expect(winmdVectorAt(&vector, 1)).toBeErr();
    expect(winmdVectorAt(&vector, -1)).toBeErr();
    expect(first.release()?).toBeTrue();
    expect(vector.release()?).toBeTrue();
    const oversized = (unsafe adoptCom(unsafe makeVector(1)))?;
    expect(winmdVectorSize(&oversized)).toBeErr();
    expect(oversized.release()?).toBeTrue();
    expect(unsafe toastRefs()).toBe(u64(0));
}
