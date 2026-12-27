import { bluezAdapterPresent, bluezGattRead, bluezGattWrite } from "./nearby";
import { testPlayer } from "./media";
import { testSession } from "./session";
import { linuxLocationFix } from "./location";
import { sendLauncherBadge, clearLauncherBadge } from "./progress";
import { expect } from "std/testing";
import { installLinuxNativeNotificationAdapter } from "./notifications";

test "D-Bus lifetime, MPRIS properties and commands, notifications, location and BlueZ" {
    testSession()?;
    testPlayer()?;
    sendLauncherBadge("demo.desktop", 12, false)?;
    clearLauncherBadge("demo.desktop")?;
    const fix = linuxLocationFix(3000)?;
    expect(fix.timestampMs).toBe(u64(1700000000456));
    expect(fix.latitude).toBe(-11.5);
    expect(fix.longitude).toBe(36.25);
    // An invalid microsecond component must never become a fabricated time.
    expect(linuxLocationFix(3000)).toBeErr();

    expect(bluezAdapterPresent()).toBeFalse();
    expect(bluezAdapterPresent()).toBeTrue();
    const path = "/org/bluez/hci0/dev_test/char1";
    expect(bluezGattRead("bad path", 2)).toBeErr();
    const values = bluezGattRead(path, 2)?;
    expect(values.length).toBe(2);
    expect(values[0]).toBe(u8(0));
    expect(values[1]).toBe(u8(128));
    expect(bluezGattRead(path, 8)).toBeErr();
    const outgoing: u8[] = [0, 128, 255];
    expect(bluezGattWrite(path, &outgoing)?).toBe(3);

    const adapter = installLinuxNativeNotificationAdapter()?;
    defer { const _ = adapter.close(); }
    const actions = ["retry"];
    expect(adapter.show("job", "Invalid", "Timeout", actions, -2)).toBeErr();
    expect(adapter.show("job", "First", "Запуск", actions, -1)?).toBe(u64(73));
    expect(adapter.show("job", "Next", "Готово", actions, -1)?).toBe(u64(73));
    expect(adapter.pendingSignals()).toBe(1);
    expect(adapter.pendingSignals()).toBe(1);
    const clicked = adapter.pump()?;
    expect(clicked.length).toBe(1);
    expect(clicked[0].notificationId).toBe(u32(73));
    expect(clicked[0].actionKey ?? "").toBe("retry");
    expect(adapter.pump()?).toHaveLength(0);
    expect(adapter.pendingSignals()).toBe(0);
    expect(adapter.withdraw("job")?).toBeTrue();
    const closed = adapter.pump()?;
    expect(closed.length).toBe(1);
    expect(closed[0].closedReason ?? u32(0)).toBe(u32(3));
    expect(adapter.withdraw("job")?).toBeFalse();
    expect(adapter.show("job", "Last", "Done", actions, -1)).toBeErr();
    expect(adapter.close()).toBeOk();
    expect(adapter.pump()).toBeErr();
}
