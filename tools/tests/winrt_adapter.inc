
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
