import { expect } from "std/testing";
import { JNIHost, withJNIHost, jniCurrentContext } from "./jni";
import { JValue, javaInt, javaVoid } from "./calls";
import {
    NativeTransferState, androidTransferStart, androidTransferSnapshot,
    androidTransferCancel, androidTransferResume, androidWorkManagerStart,
    nativeTransferClose, nativeTransferSnapshot, nativeTransferCancel, nativeTransferStart, nativeTransferProbe
} from "./transfers";
import {
    TransferDescriptor, TransferDirection, TransferState, transferNoRetry
} from "std/system/transfers";

unsafe fn runOnHost(host: &JNIHost): Result<null, string> {
    const context = jniCurrentContext(host)?;
    let job = new TransferDescriptor {
        identifier: "sample-download",
        direction: TransferDirection.Download,
        source: "https://example.test/data.bin",
        destination: "/cache/data.bin",
        totalBytes: u64(7000000000),
        offsetBytes: u64(0),
        etag: null,
        digestSha256: null,
        retry: transferNoRetry(),
        state: TransferState.Pending,
        attempts: 0,
        nextAttemptMillis: i64(0),
        lastError: null
    };
    const first = androidTransferStart(host, &job, i64(0))?;
    const probe = nativeTransferProbe()?;
    expect(probe.framework).toBe("DownloadManager");
    const second = nativeTransferStart(&job, i64(0))?;
    const reading = androidTransferSnapshot(host, first)?;
    expect(reading.state).toBe(NativeTransferState.Running);
    expect(reading.offsetBytes).toBe(u64(5000000000));
    expect(reading.totalBytes).toBe(u64(7000000000));
    expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    javaVoid(host, context, "missingColumn", "(Z)V", [JValue.Boolean(true)])?;
    expect(androidTransferSnapshot(host, first)).toBeErr();
    expect(javaInt(host, context, "cursors", "()I", [])?).toBe(0);
    javaVoid(host, context, "missingColumn", "(Z)V", [JValue.Boolean(false)])?;
    expect(androidTransferResume(host, first)).toBeErr();
    androidTransferCancel(host, first)?;
    androidTransferCancel(host, first)?;
    expect(androidTransferSnapshot(host, first)?.state).toBe(NativeTransferState.Cancelled);
    expect(nativeTransferClose(first)?).toBeTrue();
    expect(nativeTransferClose(first)?).toBeFalse();

    javaVoid(host, context, "finish", "()V", [])?;
    expect(nativeTransferSnapshot(second)?.state).toBe(NativeTransferState.Completed);
    expect(nativeTransferCancel(second)).toBeErr();
    expect(nativeTransferClose(second)?).toBeTrue();

    job.offsetBytes = u64(1);
    expect(androidTransferStart(host, &job, i64(0))).toBeErr();
    job.offsetBytes = u64(0);
    job.direction = TransferDirection.Upload;
    job.identifier = "sample-upload";
    job.source = "/cache/local.bin";
    job.destination = "https://example.test/upload";
    expect(androidTransferStart(host, &job, i64(0))).toBeErr();
    const upload = androidWorkManagerStart(host, "sample.TransferWorker", &job, i64(0))?;
    const waiting = androidTransferSnapshot(host, upload)?;
    expect(waiting.direction).toBe(TransferDirection.Upload);
    expect(waiting.state).toBe(NativeTransferState.Starting);
    const active = nativeTransferSnapshot(upload)?;
    expect(active.state).toBe(NativeTransferState.Running);
    expect(active.direction).toBe(TransferDirection.Upload);
    const pending = nativeTransferSnapshot(upload)?;
    expect(pending.state).toBe(NativeTransferState.Running);
    nativeTransferCancel(upload)?;
    expect(nativeTransferSnapshot(upload)?.state).toBe(NativeTransferState.Cancelled);
    expect(nativeTransferClose(upload)?).toBeTrue();

    const retired = androidWorkManagerStart(host, "sample.TransferWorker", &job, i64(0))?;
    expect(nativeTransferSnapshot(retired)?.state).toBe(NativeTransferState.Starting);
    expect(nativeTransferClose(retired)?).toBeTrue();
    expect(nativeTransferSnapshot(retired)).toBeErr();

    const completed = androidWorkManagerStart(host, "sample.TransferWorker", &job, i64(0))?;
    expect(nativeTransferSnapshot(completed)?.state).toBe(NativeTransferState.Starting);
    javaVoid(host, context, "finishWork", "()V", [])?;
    expect(nativeTransferSnapshot(completed)?.state).toBe(NativeTransferState.Completed);
    expect(nativeTransferClose(completed)?).toBeTrue();
    return Ok(null);
}

export fn runTransfers(): Result<null, string> {
    return unsafe withJNIHost((host: &JNIHost): Result<null, string> => unsafe runOnHost(host))?;
}
