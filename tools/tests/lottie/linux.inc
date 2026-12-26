import { expect } from "std/testing";
import native fn hostLive(): int from "host";
import native fn hostFail(value: int): void from "host";
import native fn hostLibraries(): int from "host";

test "Wayland keeps the listener alive through dispatch and disposes the callback once" {
    let source = unsafe openLottieWaylandFrameSource(20, 10, 60)?;
    let old = clone(source);
    expect(source.wait()).toBeErr();
    unsafe hostFail(1);
    expect(source.request()).toBeErr();
    expect(unsafe hostLive()).toBe(0);
    unsafe hostFail(0);
    source.request()?;
    expect(source.request()).toBeErr();
    expect(unsafe hostLive()).toBe(1);
    const first = source.wait()?;
    expect(first.hostNanos).toBe(i64(864000000000000));
    expect(unsafe hostLive()).toBe(0);
    source.request()?;
    const second = source.wait()?;
    expect(second.slots).toBe(1);
    expect(source.measuredRefreshHzPermille()).toBe(60002);
    source.request()?;
    source.pause()?;
    expect(unsafe hostLive()).toBe(0);
    expect(source.request()).toBeErr();
    source.resume()?;
    source.request()?;
    source.close()?;
    expect(unsafe hostLive()).toBe(0);
    expect(unsafe hostLibraries()).toBe(0);
    old.close()?;
    expect(old.request()).toBeErr();
}
