import { expect } from "std/testing";
import native fn hostTick(seconds: f64, stale: bool): void from "host";
import native fn hostLive(): int from "host";
import native fn hostLibraries(): int from "host";

test "CADisplayLink hands off the newest frame once, including after a long uptime" {
    let host = openLottieCadisplayLink(120)?;
    let old = clone(host);
    expect(host.maximumRefreshHz()).toBe(120);
    expect(openLottieCadisplayLink(60)).toBeErr();
    expect(host.drain()? == null).toBeTrue();
    unsafe hostTick(864000.0, false);
    unsafe hostTick(864000.008333333, false);
    const latest = host.drain()?;
    expect(latest != null).toBeTrue();
    expect(host.drain()? == null).toBeTrue();
    unsafe hostTick(864000.016666667, false);
    expect(host.drain()? != null).toBeTrue();
    expect(host.measuredRefreshHzPermille()).toBe(120005);
    host.pause()?;
    unsafe hostTick(864001.0, false);
    expect(host.drain()? == null).toBeTrue();
    host.resume()?;
    unsafe hostTick(864001.0, true);
    expect(host.drain()? == null).toBeTrue();
    host.close()?;
    expect(unsafe hostLive()).toBe(0);
    let next = openLottieCadisplayLink(120)?;
    old.close()?;
    unsafe hostTick(864002.0, false);
    expect(next.drain()? != null).toBeTrue();
    next.close()?;
    expect(unsafe hostLive()).toBe(0);
    expect(unsafe hostLibraries()).toBe(0);
}
