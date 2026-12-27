import { ContactRecord } from "std/system/contacts";
import { clone } from "std/memory";
import { expect } from "std/testing";
import { jniCurrentContext, jniDeleteLocal, JNIHost, withJNIHost } from "./jni";
import { javaInt, javaObject, javaVoid, JValue } from "./calls";
import { androidCalendarBackend, androidContactsBackend } from "./contacts";

unsafe fn runOnHost(host: &JNIHost): Result<null, string> {
    const context = jniCurrentContext(host)?;
    const resolver = javaObject(host, context, "getContentResolver", "()Landroid/content/ContentResolver;", [])?;
    defer jniDeleteLocal(host, resolver);
    const backend = androidContactsBackend();
    const listed = backend.list(1)?;
    expect(listed.length).toBe(1);
    let record = clone(listed[0]);
    expect(record.id).toBe("4200000001");
    expect(record.givenName).toBe("Ada Marie");
    expect(record.familyName).toBe("Lee");
    expect(record.organization).toBe("Imaging");
    expect(record.revision).toBe(u64(4400000001));
    expect(record.phones.length).toBe(2);
    expect(record.emails[0]).toBe("user@example.org");
    expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    for (let mode = 1; mode <= 2; mode += 1) {
        javaVoid(host, resolver, "setMode", "(I)V", [JValue.Int(mode)])?;
        expect(backend.list(1)).toBeErr();
        expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    }
    record.givenName = "Grace";
    record.organization = "Observatory";
    record.phones = ["222"];
    javaVoid(host, resolver, "setMode", "(I)V", [JValue.Int(3)])?;
    expect(backend.save(clone(record))).toBeErr();
    expect(javaInt(host, resolver, "attempts", "()I", [])?).toBe(0);
    javaVoid(host, resolver, "setMode", "(I)V", [JValue.Int(4)])?;
    expect(backend.save(clone(record))).toBeErr();
    expect(javaInt(host, resolver, "attempts", "()I", [])?).toBe(1);
    javaVoid(host, resolver, "setMode", "(I)V", [JValue.Int(0)])?;
    const unchanged = backend.list(1)?;
    expect(unchanged[0].givenName).toBe("Ada Marie");
    const updated = backend.save(clone(record))?;
    expect(updated.revision).toBe(u64(4400000002));
    expect(backend.save(record)).toBeErr();
    expect(javaInt(host, resolver, "attempts", "()I", [])?).toBe(2);
    const refreshed = backend.list(1)?;
    expect(refreshed[0].phones.length).toBe(1);
    expect(refreshed[0].phones[0]).toBe("222");
    expect(refreshed[0].organization).toBe("Observatory");
    expect(refreshed[0].givenName).toBe("Grace");
    const inserted = backend.save(new ContactRecord {
        id: "draft", revision: u64(0), givenName: "Jin", familyName: "",
        organization: "Lens", phones: ["555"], emails: ["new@example.org"]
    })?;
    expect(inserted.id).toBe("990");
    expect(inserted.revision).toBe(u64(7));
    expect(backend.remove("990/..")).toBeErr();
    expect(backend.remove(&inserted.id)?).toBeTrue();
    expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    const calendar = androidCalendarBackend();
    const events = calendar.events(u64(1699999900000), u64(1700000100000), 5)?;
    expect(events.length).toBe(1);
    let event = clone(events[0]);
    expect(event.startMs).toBe(u64(1700000000000));
    expect(event.timeZoneOffsetMinutes).toBe(345);
    event.title = "Updated";
    const changed = calendar.save(clone(event))?;
    expect(changed.id).toBe("17");
    javaVoid(host, resolver, "setMode", "(I)V", [JValue.Int(5)])?;
    expect(calendar.save(clone(event))).toBeErr();
    event.revision = u64(0);
    event.timeZoneOffsetMinutes = -210;
    const created = calendar.save(clone(event))?;
    expect(created.id).toBe("18");
    event.allDay = true;
    expect(calendar.save(event)).toBeErr();
    expect(calendar.remove("18")?).toBeTrue();
    expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    return Ok(null);
}

export fn runContacts(): Result<null, string> {
    return unsafe withJNIHost((host: &JNIHost): Result<null, string> => unsafe runOnHost(host))?;
}
