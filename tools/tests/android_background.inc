import { Pointer } from "std/ffi";
import { runContacts } from "./contact_checks";
import { runDocuments } from "./document_checks";
import { runLocation } from "./location_checks";
import { runTransfers } from "./transfer_checks";
import { share, read, write } from "std/memory";
import { expect } from "std/testing";
import { withEnvironment, withBorrowedAndroidContext } from "./jni";
import {
    AndroidBackgroundConfig, androidBackgroundNativeAdapter, androidBackgroundDelivered
} from "./background";
import { BackgroundNetwork, BackgroundPower } from "std/system/background";
import {
    backgroundNativeService, BackgroundNativeRegistration
} from "std/system/background/native";
import native fn openVM(): Pointer from "provider" as "teyra_alarm_environment";
import native fn context(): Pointer from "provider" as "teyra_alarm_context";
import native fn count(): int from "provider" as "teyra_alarm_count";
import native fn fireOnce(): int from "provider" as "teyra_alarm_fire_once";
import native fn stopVM(): void from "provider" as "teyra_alarm_stop";

fn runAlarms(): Result<null, string> {
    runContacts()?;
    runLocation()?;
    runTransfers()?;
    runDocuments()?;
    const config = new AndroidBackgroundConfig { receiverClassName: "sample.AlarmReceiver" };
    const service = backgroundNativeService(androidBackgroundNativeAdapter(&config));
    const deliveries = share(0);
    const callback = () => write(deliveries, value => { value += 1; });
    let job = new BackgroundNativeRegistration {
        identifier: "dev.sample.sync",
        intervalSeconds: 900,
        repeats: true,
        network: BackgroundNetwork.Any,
        power: BackgroundPower.Any,
        deadlineMillis: null
    };

    const invalid = new AndroidBackgroundConfig { receiverClassName: "sample..Missing" };
    const missing = backgroundNativeService(androidBackgroundNativeAdapter(&invalid));
    expect(missing.schedule(&job, callback)).toBeErr();
    expect(unsafe count()).toBe(0);
    const first = service.schedule(&job, callback)?;
    expect(first > u64(0)).toBeTrue();
    expect(unsafe count()).toBe(1);
    expect(androidBackgroundDelivered("not-the-task")?).toBeFalse();
    expect(androidBackgroundDelivered(&job.identifier)?).toBeTrue();
    expect(service.suspend(&job.identifier)?).toBeTrue();
    expect(unsafe count()).toBe(0);
    expect(androidBackgroundDelivered(&job.identifier)?).toBeFalse();
    expect(service.resume(&job.identifier)?).toBeTrue();

    job.intervalSeconds = 1800;
    const second = service.schedule(&job, callback)?;
    expect(second > u64(0)).toBeTrue();
    expect(unsafe count()).toBe(1);
    expect(androidBackgroundDelivered(&job.identifier)?).toBeTrue();
    expect(read(deliveries, n => n)).toBe(2);
    expect(service.cancel(&job.identifier)?).toBeTrue();
    expect(androidBackgroundDelivered(&job.identifier)?).toBeFalse();
    expect(unsafe count()).toBe(0);

    job.repeats = false;
    job.intervalSeconds = 0;
    job.identifier = "dev.sample.single";
    const once = service.schedule(&job, callback)?;
    expect(once > u64(0)).toBeTrue();
    expect(unsafe fireOnce()).toBe(1);
    expect(androidBackgroundDelivered(&job.identifier)?).toBeTrue();
    expect(androidBackgroundDelivered(&job.identifier)?).toBeFalse();
    expect(read(deliveries, n => n)).toBe(3);
    // Java hashes for these names collide. The full action keeps them distinct.
    job.identifier = "dev.sample.Aa";
    expect(service.schedule(&job, callback)).toBeOk();
    job.identifier = "dev.sample.BB";
    expect(service.schedule(&job, callback)).toBeOk();
    expect(unsafe count()).toBe(2);
    expect(service.cancel("dev.sample.Aa")?).toBeTrue();
    expect(unsafe count()).toBe(1);
    expect(service.close()?).toBe(2);
    expect(unsafe count()).toBe(0);
    return Ok(null);
}

test "Android contacts, location, alarms, transfers and document pickers use the checked JNI contracts" {
    const env = unsafe openVM();
    if env.isNull() { return Err("could not start the test JVM"); }
    defer { unsafe stopVM(); }
    const app = unsafe context();
    if app.isNull() { return Err("could not create the test context"); }
    const result = unsafe withEnvironment(env, () =>
        unsafe withBorrowedAndroidContext(app, runAlarms)
    )?;
    const scheduled = result?;
    scheduled?;
}
