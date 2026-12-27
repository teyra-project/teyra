import { expect } from "std/testing";
import { clone } from "std/memory";
import { nullPointer } from "std/ffi";
import { JNIHost, withJNIHost, jniCurrentContext, jniDeleteLocal } from "./jni";
import { JValue, javaInt, javaBoolean, javaObject } from "./calls";
import { nativeDocumentAdapter, teyraAndroidDocumentResult } from "./documents";
import { DocumentFilter, DocumentPickerRequest, DocumentPickerMode } from "std/system/documents";

unsafe fn exerciseDocuments(host: &JNIHost): Result<null, string> {
    const activity = jniCurrentContext(host)?;
    const port = nativeDocumentAdapter()?;
    const request = new DocumentPickerRequest {
        mode: DocumentPickerMode.OpenFile,
        title: "Pick a note",
        filters: [new DocumentFilter {name: "Text", extensions: ["txt"], mimeTypes: ["text/plain"]}],
        suggestedName: null, startDirectory: null, maximumItems: 1
    };
    // Opening a pending native panel cannot synchronously return a document.
    const result = port.present(&request);
    if !port.pending() {
        match result { Err(message) => { return Err(message); }, _ => { return Err("panel was not started"); } }
    }
    expect(javaBoolean(host, activity, "openedDocument", "()Z", [])?).toBeTrue();
    const code = javaInt(host, activity, "requestCode", "()I", [])?;
    const data = javaObject(host, activity, "answer", "(I)Landroid/content/Intent;", [JValue.Int(1)])?;
    defer jniDeleteLocal(host, data);
    teyraAndroidDocumentResult(code + 1, 0, nullPointer());
    expect(port.pending()).toBeTrue();
    expect(port.present(&request)).toBeErr();
    teyraAndroidDocumentResult(code, -1, clone(data));
    const selected = port.takeResult()?;
    expect(selected.paths[0]).toBe("content://sample/one");
    expect(port.takeResult()).toBeErr();
    const scope = port.acquireScope(&selected.paths[0], &selected.bookmark, u64(1))?;
    expect(scope.active).toBeTrue();
    expect(port.acquireScope("content://sample/other", &selected.bookmark, u64(1))).toBeErr();
    expect(javaInt(host, activity, "grants", "()I", [])?).toBe(1);

    expect(port.photoPicker(2, true, true, false)).toBeErr();
    expect(port.pending()).toBeTrue();
    expect(javaBoolean(host, activity, "openedPhotos", "()Z", [])?).toBeTrue();
    const pair = javaObject(host, activity, "answer", "(I)Landroid/content/Intent;", [JValue.Int(2)])?;
    defer jniDeleteLocal(host, pair);
    teyraAndroidDocumentResult(javaInt(host, activity, "requestCode", "()I", [])?, -1, clone(pair));
    const images = port.takeResult()?;
    expect(images.paths).toHaveLength(2);
    expect(images.paths[1]).toBe("content://sample/1");
    expect(images.bookmark == null).toBeTrue();

    expect(port.present(&request)).toBeErr();
    teyraAndroidDocumentResult(javaInt(host, activity, "requestCode", "()I", [])?, -1, clone(pair));
    expect(port.takeResult()).toBeErr();
    expect(javaInt(host, activity, "grants", "()I", [])?).toBe(1);

    expect(port.present(&request)).toBeErr();
    teyraAndroidDocumentResult(javaInt(host, activity, "requestCode", "()I", [])?, 0, nullPointer());
    const cancelled = match port.takeResult() {
        Err(reason) => reason, _ => { return Err("accepted cancellation"); }
    };
    expect(cancelled).toBe("cancelled");
    expect(port.pending()).toBeFalse();
    expect(port.photoPicker(9, true, false, false)).toBeErr();
    expect(port.pending()).toBeFalse();

    expect(port.present(&request)).toBeErr();
    const past = javaInt(host, activity, "requestCode", "()I", [])?;
    const _ = port.dismiss()?;
    expect(port.present(&request)).toBeErr();
    teyraAndroidDocumentResult(past, -1, clone(data));
    expect(port.pending()).toBeTrue();
    const current = javaInt(host, activity, "requestCode", "()I", [])?;
    teyraAndroidDocumentResult(current, -1, clone(data));
    expect(port.present(&request)).toBeErr();
    expect(port.pending()).toBeFalse();
    expect(port.takeResult()?.paths[0]).toBe("content://sample/one");
    expect(javaInt(host, activity, "grants", "()I", [])?).toBe(2);

    for (let attempt = 0; attempt < 32; attempt += 1) {
        expect(port.photoPicker(2, true, true, false)).toBeErr();
        const next = javaInt(host, activity, "requestCode", "()I", [])?;
        teyraAndroidDocumentResult(next, -1, clone(pair));
        expect(port.takeResult()?.paths).toHaveLength(2);
    }
    return Ok(null);
}

export fn runDocuments(): Result<null, string> => unsafe withJNIHost(host => unsafe exerciseDocuments(host))?;
