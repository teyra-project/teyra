import { expect } from "std/testing";
import { clone } from "std/memory";
import { allocate, release } from "std/raw";
import { fromAddress } from "std/ffi";
import {
    appendInt64, appendObjectPath, appendString, iterAppend, iterInit, iterInt64,
    iterNext, iterObjectPath, iterString, newSignal, openArray, openSession, openVariant
} from "./dbus";

export fn testSession(): Result<null, string> {
    const bus = openSession()?;
    const other = openSession()?;
    const busAlias = clone(bus);
    defer { bus.close(); other.close(); }
    const name = "org.example.Teyra.Session";
    expect(bus.requestName("invalid name")).toBeErr();
    expect(bus.requestName(":1.2")).toBeErr();
    bus.requestName(name)?;
    busAlias.requestName(name)?;
    expect(other.requestName(name)).toBeErr();
    expect(other.releaseName(name)).toBeErr();

    const path = "/org/example/Player";
    const interface = "org.example.Player";
    expect(newSignal("invalid", interface, "Changed")).toBeErr();
    expect(newSignal(path, "invalid", "Changed")).toBeErr();
    expect(newSignal(path, interface, "bad member")).toBeErr();
    const message = newSignal(path, interface, "Changed")?;
    const alias = clone(message);
    expect(message.kind()).toBe(4);
    expect(message.interface()).toBe(interface);
    expect(message.member()).toBe("Changed");
    expect(message.path()).toBe(path);
    expect(message.newReturn()).toBeErr();
    expect(message.newError("org.example.Error", "failure")).toBeErr();
    const iter = unsafe allocate(u64(128));
    const child = unsafe allocate(u64(128));
    const ia = iter.address();
    const ca = child.address();
    defer { unsafe release(unsafe fromAddress(ia)); unsafe release(unsafe fromAddress(ca)); }
    expect(iterAppend(&message, &iter)).toBeTrue();
    expect(appendObjectPath(&iter, "invalid")).toBeErr();
    expect(openArray(&iter, "(", &child)).toBeErr();
    expect(openVariant(&iter, "xx", &child)).toBeErr();
    appendString(&iter, "payload")?;
    appendInt64(&iter, i64(-4700000000))?;
    appendObjectPath(&iter, path)?;
    expect(iterInit(&alias, &iter)).toBeTrue();
    expect(iterInt64(&iter)).toBeErr();
    expect(iterObjectPath(&iter)).toBeErr();
    expect(iterString(&iter)?).toBe("payload");
    expect(iterNext(&iter)).toBeTrue();
    expect(iterString(&iter)).toBeErr();
    expect(iterInt64(&iter)?).toBe(i64(-4700000000));
    expect(iterNext(&iter)).toBeTrue();
    expect(iterObjectPath(&iter)?).toBe(path);
    expect(bus.send(&message)? > u32(0)).toBeTrue();
    expect(iterAppend(&alias, &iter)).toBeFalse();
    expect(bus.send(&alias)).toBeErr();
    expect(message.unref()).toBeTrue();
    expect(alias.closed()).toBeTrue();
    expect(alias.unref()).toBeFalse();
    expect(alias.kind()).toBe(0);
    expect(alias.path()).toBe("");
    expect(alias.newReturn()).toBeErr();
    expect(bus.send(&alias)).toBeErr();
    expect(iterInit(&alias, &iter)).toBeFalse();

    expect(busAlias.close()).toBeTrue();
    expect(bus.closed()).toBeTrue();
    expect(bus.close()).toBeFalse();
    expect(bus.requestName(name)).toBeErr();
    expect(bus.releaseName(name)).toBeErr();
    expect(bus.poll()).toBeErr();
    expect(bus.takeMessage()).toBeErr();
    other.requestName(name)?;
    other.releaseName(name)?;
    expect(other.releaseName(name)).toBeErr();
    return Ok(null);
}
