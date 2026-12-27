import { expect } from "std/testing";
import { macUsbOpen } from "./adapter";
import native fn timeoutMillis(): int from "probe" as "usbTimeoutMillis";
import native fn destroyed(): int from "probe" as "usbDestroyed";

test "USB requests pass per-session timeouts through the Objective-C ABI" {
    expect(macUsbOpen(123, 456, 99)).toBeErr();
    expect(macUsbOpen(123, 456, 60001)).toBeErr();
    const short = macUsbOpen(123, 456, 125)?;
    const long = macUsbOpen(123, 456, 60000)?;
    const data = short.controlIn(u8(0x80), u8(1), u16(0x4321), u16(4), 2)?;
    expect(data).toEqual([u8(0x5a), u8(0x5a)]);
    expect(unsafe timeoutMillis()).toBe(125);
    const out: u8[] = [u8(0x3c), u8(0x12)];
    expect(long.controlOut(u8(0), u8(1), u16(0x4321), u16(4), &out)?).toBe(2);
    expect(unsafe timeoutMillis()).toBe(60000);
    expect(short.controlOut(u8(0), u8(1), u16(0x4321), u16(4), &out)?).toBe(2);
    expect(unsafe timeoutMillis()).toBe(125);
    expect(short.transferred()).toBe(u64(4));
    expect(short.close()?).toBeTrue();
    expect(short.close()?).toBeFalse();
    expect(long.close()?).toBeTrue();
    expect(unsafe destroyed()).toBe(2);
}

test "USB rejects impossible transfer sizes and reads a native failure description" {
    const device = macUsbOpen(123, 456, 100)?;
    const data: u8[] = [u8(0)];
    expect(device.controlIn(u8(0x80), u8(2), u16(0), u16(0), 1)).toBeErr();
    expect(device.controlOut(u8(0), u8(2), u16(0), u16(0), &data)).toBeErr();
    expect(device.transferred()).toBe(u64(0));
    match device.controlIn(u8(0x80), u8(3), u16(0), u16(0), 1) {
        Err(message) => { expect(message).toBe("USB control transfer failed: Transfer timed out"); },
        Ok(_) => { panic("accepted failed control request"); }
    }
    expect(device.close()?).toBeTrue();
}
