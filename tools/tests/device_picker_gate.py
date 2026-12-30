"""Run both forms of --device in a PTY with a local Android SDK fixture."""

import json
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import termios
import time


def interactive(command, root, env, keys):
    master, slave = pty.openpty()
    before = termios.tcgetattr(slave)
    output = bytearray()
    process = subprocess.Popen(command, cwd=root, env=env, stdin=slave, stdout=slave, stderr=slave)
    try:
        deadline = time.monotonic() + 35
        sent = False
        watching = False
        while time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output.extend(os.read(master, 65536))
                if not sent and b"Enter select" in output:
                    os.write(master, keys)
                    sent = True
                # A PTY can split the following UTF-8 separator between reads.
                # Decode only through the complete watcher announcement.
                marker = output.find(b"watching", output.find(b"mobile rebuild"))
                end = output.find(b"\n", marker) if marker >= 0 else -1
                if end >= 0:
                    assert "--dev" in command and process.poll() is None
                    del output[end + 1:]
                    watching = True
                    break
            elif process.poll() is not None:
                break
        else:
            raise AssertionError(f"device picker timed out: {output!r}")
        after = termios.tcgetattr(slave)
        # Darwin sets transient PENDIN when switching back to canonical input.
        for attrs in (before, after):
            attrs[3] &= ~getattr(termios, "PENDIN", 0)
        assert after == before, "terminal settings were not restored"
        assert sent, output
        if watching:
            process.terminate()
            process.wait(timeout=3)
            return 0, output.decode()
        return process.wait(timeout=3), output.decode()
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)
        os.close(slave)


def android_fixture(root):
    (root / "project.json").write_text(json.dumps({
        "name": "mobile", "type": "app", "entry": "main.te", "defaultTarget": "host",
        "targets": {"phone": "aarch64-linux-android33"},
    }))
    (root / "main.te").write_text("fn main(): int => 0;\n")
    sdk = root / "sdk"
    adb = sdk / "platform-tools/adb"
    adb.parent.mkdir(parents=True)
    calls = root / "calls"
    adb.write_text("""#!/bin/sh
if [ "$1" = devices ]; then
    printf 'List of devices attached\\n'
    printf 'pixel-1  device model:Pixel_9\\n'
    printf 'hidden   offline\\n'
    printf 'pending  unauthorized\\n'
    printf 'pixel-2  device model:Pixel_9\\n'
    printf 'emulator-5554\\tdevice model:Small_Phone\\n'
    exit 0
fi
echo "$@" >> "$CALLS"
""")
    adb.chmod(0o755)
    project = root / "android"
    output = project / "app/build/outputs/apk/debug"
    output.mkdir(parents=True)
    (project / "app/build.gradle").touch()
    # Simulate the checked source report emitted by the Teyra Gradle step.
    (project / "gradlew").write_text("""echo build >> "$CALLS"
if [ -n "$TEYRA_DEV_JSX_REPORT" ]; then
    python3 -c 'import json, pathlib, os; f=pathlib.Path("main.te").resolve(); s=f.read_text(); assert "reject" not in s; pathlib.Path(os.environ["TEYRA_DEV_JSX_REPORT"]).write_text(json.dumps({str(f):s}))'
fi
""")
    (output / "output-metadata.json").write_text(json.dumps({
        "applicationId": "test.picker", "elements": [{"outputFile": "app-debug.apk"}],
    }))
    env = dict(os.environ, TERM="xterm-256color", ANDROID_SDK_ROOT=str(sdk),
               TEYRA_CLANG="/usr/bin/false", CALLS=str(calls), NO_COLOR="1")
    return env, calls


def check(cli, root):
    env, calls = android_fixture(root)
    run = [cli, "run", "--dev", "--device"]
    app = [cli, "app", "run", "--target", "android", "--device", "--dev"]
    for command, keys, wanted in [
        (run, b"\x1b[B\r", "pixel-2"),
        (app, b"\x1b[A\r", "emulator-5554"),
        ([cli, "run", "--device", "--target", "phone"], b"\x1b[B\x1b[A\r", "pixel-1"),
    ]:
        status, text = interactive(command, root, env, keys)
        assert status == 0 and "Pixel 9" in text and "pixel-2" in text, text
        assert "hidden" not in text and "pending" not in text and "\x1b[1;36m" not in text
        build, install, launch = calls.read_text().splitlines()
        assert build == "build" and install.startswith(f"-s {wanted} install -r ")
        assert launch.startswith(f"-s {wanted} shell am start ")
        calls.unlink()
    for keys in (b"\x1b", b"\x03"):
        status, text = interactive(run, root, env, keys)
        assert status == 130 and "cancelled" in text and not calls.exists(), (status, text)

    batch = subprocess.run(run, cwd=root, env=env, capture_output=True, input=b"", timeout=10)
    assert batch.returncode != 0 and b"interactive terminal" in batch.stderr and not calls.exists()
    direct = subprocess.run([cli, "run", "--target", "android", "--device", "pixel-2"],
                            cwd=root, env=env, capture_output=True, input=b"", timeout=10)
    assert direct.returncode == 0 and b"Select device" not in direct.stdout, direct
    assert "-s pixel-2 install" in calls.read_text()
    calls.unlink()
    watcher = subprocess.Popen(
        [cli, "run", "--dev", "--target", "android", "--device", "pixel-2"],
        cwd=root, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
    )
    def expect(message):
        deadline = time.monotonic() + 15
        output = bytearray()
        while message not in output and time.monotonic() < deadline:
            if select.select([watcher.stderr], [], [], .1)[0]:
                block = os.read(watcher.stderr.fileno(), 16384)
                assert block, output
                output.extend(block)
        assert message in output, output
    try:
        expect(b"watching")
        (root / "main.te").write_text("reject")
        expect(b"kept previous version")
        assert calls.read_text().count("install -r") == 1
        (root / "main.te").write_text("fn main(): int => 1;\n")
        expect(b"restarted application")
        records = calls.read_text()
        assert records.count("-s pixel-2 install -r") == 2, records
        assert records.count("-s pixel-2 shell am start") == 2, records
        assert records.splitlines().count("build") == 3, records
    finally:
        watcher.terminate()
        watcher.wait(timeout=5)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="teyra-device-picker-") as directory:
        check(str(Path(sys.argv[1]).resolve()), Path(directory))
    print("Device picker, cancellation, terminal restoration and serial forwarding passed")
