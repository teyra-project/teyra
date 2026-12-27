import { expect } from "std/testing";
import { share, read, write } from "std/memory";
import { MediaCommand, MediaMetadata, MediaSessionSnapshot, PlaybackState } from "std/system/media_session";
import { MediaRemoteCommandEvent } from "std/system/media_session/platform";
import { openSession } from "./dbus";
import { linuxMediaClose, linuxMediaNativeSupport, linuxMediaPump, linuxMediaPublisher, linuxMediaRemoteBackend } from "./media_session";

import native fn request(scenario: int): int from "mpris-probe" as "send_request";
import native fn reply(scenario: int): int from "mpris-probe" as "poll_reply";
import native fn stopClient(): void from "mpris-probe" as "stop_client";

fn invoke(scenario: int): Result<null, string> {
    if unsafe request(scenario) != 1 { return Err("MPRIS client could not send request " + scenario.toString()); }
    for (let attempt = 0; attempt < 1000; attempt += 1) {
        const _ = linuxMediaPump()?;
        const status = unsafe reply(scenario);
        if status == 1 { return Ok(null); }
        if status < 0 { return Err("invalid MPRIS reply for request " + scenario.toString()); }
    }
    return Err("no MPRIS reply");
}

export fn testPlayer(): Result<null, string> {
    defer { unsafe stopClient(); }
    expect(linuxMediaNativeSupport().nativeExecution).toBeFalse();
    const publisher = linuxMediaPublisher("TeyraFixture")?;
    expect(linuxMediaNativeSupport().nativeExecution).toBeTrue();
    const controls = linuxMediaRemoteBackend("TeyraFixture")?;
    const positions = share(0);
    const sink = (event: &MediaRemoteCommandEvent): Result<null, string> => {
        write(positions, value => {
            if event.command == MediaCommand.Next { value = -1; }
            else { value = int(event.seekMillis); }
        });
        return Ok(null);
    };
    const token = controls.install([MediaCommand.Seek, MediaCommand.Next], sink)?;
    let snapshot = new MediaSessionSnapshot {
        state: PlaybackState.Paused, positionMillis: i64(4000), rate: 1.0,
        revision: u64(1), interruption: null,
        metadata: new MediaMetadata {
            title: "First", artist: "Ensemble", album: null,
            durationMillis: i64(20000), artworkUri: null
        }
    };
    publisher.publish(&snapshot)?;
    invoke(0)?;
    invoke(1)?;
    invoke(10)?;
    invoke(11)?;
    expect(read(positions, value => int(value))).toBe(-1);
    invoke(12)?;
    expect(read(positions, value => int(value))).toBe(0);
    invoke(2)?;
    expect(read(positions, value => int(value))).toBe(6500);
    invoke(3)?;
    expect(read(positions, value => int(value))).toBe(0);
    invoke(4)?;
    expect(read(positions, value => int(value))).toBe(-1);
    invoke(5)?;
    expect(read(positions, value => int(value))).toBe(6750);
    write(positions, value => { value = 1; });
    invoke(6)?;
    invoke(7)?;
    invoke(8)?;
    expect(read(positions, value => int(value))).toBe(1);
    snapshot.positionMillis = i64(5000);
    publisher.publish(&snapshot)?;
    invoke(0)?;
    snapshot.metadata.title = "Second";
    publisher.publish(&snapshot)?;
    invoke(9)?;
    invoke(5)?;
    expect(read(positions, value => int(value))).toBe(1);
    controls.remove(token)?;
    invoke(2)?;
    expect(read(positions, value => int(value))).toBe(1);
    publisher.clear()?;
    expect(linuxMediaClose()).toBeTrue();
    expect(linuxMediaClose()).toBeFalse();
    expect(linuxMediaNativeSupport().nativeExecution).toBeFalse();
    const check = openSession()?;
    defer { check.close(); }
    const name = "org.mpris.MediaPlayer2.TeyraFixture";
    check.requestName(name)?;
    expect(linuxMediaPublisher("TeyraFixture")).toBeErr();
    check.releaseName(name)?;
    const fresh = linuxMediaPublisher("TeyraFixture")?;
    expect(publisher.publish(&snapshot)).toBeErr();
    expect(publisher.clear()).toBeErr();
    expect(controls.install([MediaCommand.Play], sink)).toBeErr();
    fresh.publish(&snapshot)?;
    expect(linuxMediaClose()).toBeTrue();
    expect(linuxMediaPump()?).toBe(0);
    return Ok(null);
}
