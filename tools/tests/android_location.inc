import { LocationPermission } from "std/system/location";
import { expect } from "std/testing";
import { withJNIHost, JNIHost, jniCurrentContext } from "./jni";
import { JValue, javaInt, javaVoid } from "./calls";
import { androidLocationPermission, androidRequestLocationPermission, androidLastKnownLocation } from "./location";

unsafe fn runOnHost(host: &JNIHost): Result<null, string> {
    const context = jniCurrentContext(host)?;
    expect(androidLocationPermission()).toBe(LocationPermission.AuthorizedWhenInUse);
    expect(androidRequestLocationPermission(42)?).toBeTrue();
    expect(javaInt(host, context, "locationRequestCode", "()I", [])?).toBe(0);
    javaVoid(host, context, "grantCoarse", "(Z)V", [JValue.Boolean(false)])?;
    expect(androidLocationPermission()).toBe(LocationPermission.NotDetermined);
    expect(androidLastKnownLocation()).toBeErr();
    expect(androidRequestLocationPermission(-1)).toBeErr();
    expect(androidRequestLocationPermission(65536)).toBeErr();
    expect(androidRequestLocationPermission(42)?).toBeFalse();
    expect(javaInt(host, context, "locationRequestCode", "()I", [])?).toBe(42);
    javaVoid(host, context, "grantCoarse", "(Z)V", [JValue.Boolean(true)])?;
    const fix = androidLastKnownLocation()? ?? return Err("missing location");
    expect(fix.timestampMs).toBe(u64(1700000000020));
    expect(fix.latitude).toBe(51.125);
    expect(fix.longitude).toBe(-2.25);
    expect(fix.horizontalAccuracy).toBe(12.5);
    expect(fix.altitude).toBe(31.75);

    javaVoid(host, context, "locationMode", "(I)V", [JValue.Int(1)])?;
    const network = androidLastKnownLocation()? ?? return Err("no network fix");
    expect(network.timestampMs).toBe(fix.timestampMs);

    javaVoid(host, context, "locationMode", "(I)V", [JValue.Int(2)])?;
    expect(androidLastKnownLocation()? == null).toBeTrue();
    for (let mode = 3; mode <= 6; mode += 1) {
        javaVoid(host, context, "locationMode", "(I)V", [JValue.Int(mode)])?;
        expect(androidLastKnownLocation()).toBeErr();
    }
    javaVoid(host, context, "locationMode", "(I)V", [JValue.Int(7)])?;
    const recovered = androidLastKnownLocation()? ?? return Err("no fix after failed read");
    expect(recovered.timestampMs).toBe(fix.timestampMs);
    return Ok(null);
}

export fn runLocation(): Result<null, string> {
    return unsafe withJNIHost((host: &JNIHost): Result<null, string> => unsafe runOnHost(host))?;
}
