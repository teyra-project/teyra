import { expect } from "std/testing";
import native fn hostFrame(nanos: i64, stale: bool): void from "host";
import native fn hostPosted(): int from "host";
import native fn hostLibraries(): int from "host";

test "Choreographer delivers each frame once and ignores stale callbacks" {
    let host = openLottieChoreographer(120)?;
    let old = clone(host);
    expect(openLottieChoreographer(60)).toBeErr();
    expect(host.frameTimeNanos()).toBeErr();
    expect(host.drain()? == null).toBeTrue();
    const now = i64(864000000000000);
    unsafe hostFrame(now, false);
    expect(host.frameTimeNanos()?).toBe(now);
    expect(host.drain()? != null).toBeTrue();
    expect(host.drain()? == null).toBeTrue();
    unsafe hostFrame(now + 8333333, false);
    expect(host.drain()? != null).toBeTrue();
    expect(host.measuredRefreshHzPermille()).toBe(120005);
    host.pause()?;
    host.resume()?;
    host.resume()?;
    expect(unsafe hostPosted()).toBe(4);
    unsafe hostFrame(now + 16666666, true);
    expect(host.drain()? == null).toBeTrue();
    expect(unsafe hostPosted()).toBe(4);
    host.close()?;
    let replacement = openLottieChoreographer(60)?;
    old.close()?;
    unsafe hostFrame(now + 20000000, true);
    expect(replacement.drain()? == null).toBeTrue();
    unsafe hostFrame(now + 30000000, false);
    expect(replacement.drain()? != null).toBeTrue();
    replacement.close()?;
    expect(unsafe hostLibraries()).toBe(0);
}
