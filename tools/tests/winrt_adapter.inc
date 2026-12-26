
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
