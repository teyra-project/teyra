import { expect } from "std/testing";
import { clone } from "std/memory";
import native fn hostLive(): int from "host";

test "waitable timer accepts the first tick and measures subsequent wakeups" {
    let timer = openLottieWaitableTimer(120)?;
    let alias = clone(timer);
    const first = timer.waitNext()?;
    expect(first > 0).toBeTrue();
    expect(timer.measuredRefreshHzPermille()).toBe(0);
    const second = timer.waitNext()?;
    expect(second - first).toBe(i64(8333333));
    expect(timer.ticks()).toBe(2);
    expect(timer.measuredRefreshHzPermille()).toBe(120005);
    timer.pause()?;
    expect(alias.waitNext()).toBeErr();
    timer.resume()?;
    expect(timer.measuredRefreshHzPermille()).toBe(0);
    alias.close()?;
    expect(timer.waitNext()).toBeErr();
    timer.close()?;
    expect(unsafe hostLive()).toBe(0);
}
