"""Drive a real supervised desktop build and isolated Android tools over a PTY."""
import json
import os
from pathlib import Path
import pty
import re
import select
import shutil
import subprocess
import sys
import tempfile
import termios
import time

from device_picker_gate import android_fixture

# Keep the real UI/HMR lowering and a live process. No window, simulator,
# network connection, signing or real Android installation is needed.
APP = '''import { eprint } from "std/io";
import { toString } from "std/text";
import { Column, Node } from "std/ui";
import { UIApplication } from "std/ui/application";

import native fn pid(): int from "c" as "getpid";
import native fn pauseMicros(value: u32): int from "c" as "usleep";

fn view(): Node => <Column />;
fn label(): string => "first";

fn main(): int {
    if unsafe pid() < 0 {
        let app = new UIApplication { title: "probe", view: view };
        return app.start();
    }
    eprint("desktop-start " + label() + " pid=" + toString(unsafe pid()) + ".");
    while true {
        const _ = unsafe pauseMicros(u32(50000));
    }
    return 0;
}
'''


class Console:
    def __init__(self, cli, root, env, targets):
        self.master, self.slave = pty.openpty()
        self.before = termios.tcgetattr(self.slave)
        self.log = bytearray()
        self.cursor = 0
        self.proc = subprocess.Popen([cli, "run", "--dev", *targets], cwd=root, env=env,
                                     stdin=self.slave, stdout=self.slave, stderr=self.slave)

    def send(self, data):
        os.write(self.master, data)

    def until(self, pattern, timeout=45):
        end = time.monotonic()+timeout
        while time.monotonic() < end:
            found = re.search(pattern, self.log[self.cursor:])
            if found:
                self.cursor += found.end()
                return
            if select.select([self.master], [], [], .2)[0]:
                self.log.extend(os.read(self.master, 65536))
            elif self.proc.poll() is not None:
                break
        raise AssertionError((pattern, self.log[-2400:]))

    def finish(self, key=b"q"):
        try:
            if self.proc.poll() is None:
                self.send(key)
            assert self.proc.wait(timeout=5) == 0, self.log[-1500:]
            after = termios.tcgetattr(self.slave)
            for attrs in (after, self.before):
                attrs[3] &= ~getattr(termios, "PENDIN", 0)
            assert after == self.before, "session did not restore terminal"
            for pid in set(re.findall(rb"desktop-start \w+ pid=(\d+)\.", self.log)):
                assert_exited(int(pid))
        finally:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()
            os.close(self.master)
            os.close(self.slave)


def assert_exited(pid):
    # On Darwin a killed grandchild can briefly exist while launchd reaps it.
    deadline = time.monotonic() + 1.5
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        time.sleep(.025)
    raise AssertionError(("test child survived session", pid))


def blocked_build(cli, root):
    env, calls = android_fixture(root)
    scratch = root / "scratch"
    scratch.mkdir()
    env["TMPDIR"] = str(scratch)
    manifest = json.loads((root / "project.json").read_text())
    manifest["defaultTarget"] = "phone"
    (root / "project.json").write_text(json.dumps(manifest))
    (root / "android/gradlew").write_text(
        'echo $$ > "$CALLS"\necho building-probe >&2\nexec /bin/sleep 12\n'
    )
    term = Console(cli, root, env, [])
    try:
        term.until(b"building-probe", 10)
    finally:
        term.finish()
    assert_exited(int(calls.read_text().strip()))
    assert not list(scratch.glob("teyra-*")), list(scratch.iterdir())


def check(cli, root):
    env, calls = android_fixture(root)
    env["TEYRA_CLANG"] = shutil.which("clang") or "clang"
    env["TEYRA_BUILD_PROGRESS"] = "plain"
    (root/"project.json").write_text(json.dumps({
        "name": "session", "type": "app", "entry": "main.te", "defaultTarget": "desktop",
        "targets": {"desktop": "host", "phone": "aarch64-linux-android33"}
    }))
    (root/"main.te").write_text(APP)
    env["TEYRA_BUILD_WORKER"] = "off"
    # Opening the terminal after a build should not change the codegen
    # configuration and invalidate a perfectly usable checked baseline.
    built = subprocess.run([cli, "build", "--dev"], cwd=root, env=env,
                           capture_output=True, timeout=180)
    assert built.returncode == 0, built.stderr
    term = Console(cli, root, env, [])
    try:
        term.until(b"reload all")
        term.until(b"ready from cache")
        term.until(rb"desktop-start first pid=\d+\.", 150)
        term.send(b"d")
        term.until(b"already running")
        term.send(b"m")
        term.until(b"Enter select")
        term.send(b"\x1b[B\r")
        term.until(b"mobile rebuild .*watching")
        assert "-s pixel-2 install -r" in calls.read_text()
        term.send(b"m")
        term.until(b"Enter select")
        term.send(b"\x1b[B\r")
        term.until(b"already running")
        term.send(b"r")
        term.until(b"desktop-start first")
        assert "shell am start -S" in calls.read_text(), calls.read_text()
        assert calls.read_text().count("install -r") == 1
        # A broken revision must leave the previous generation available.
        (root/"main.te").write_text("reject")
        term.until(b"kept previous version")
        assert calls.read_text().count("install -r") == 1
        (root/"main.te").write_text(APP.replace('"first"', '"second"'))
        term.until(b"mobile dev .*restarted application")
        term.send(b"r")
        term.until(rb"desktop-start second pid=\d+\.", 90)
        assert calls.read_text().count("-s pixel-2 install -r") == 2
    finally:
        term.finish()

    calls.unlink()
    term = Console(cli, root, env, ["main.te", "--target", "desktop,phone", "--device", "pixel-1"])
    try:
        term.until(b"starting android")
        term.until(b"mobile rebuild .*watching")
        assert "-s pixel-1 install -r" in calls.read_text()
        term.send(b"m")
        term.until(b"Enter select")
        term.send(b"\r")
        term.until(b"already running")
        assert calls.read_text().count("install -r") == 1
        # The fast path picks the emulator. Choosing it again from the
        # list should find the same runner, even with a USB phone active.
        term.send(b"a")
        term.until(b"mobile rebuild .*watching")
        assert "-s emulator-5554 install -r" in calls.read_text()
        term.send(b"A")
        term.until(b"Enter select")
        term.send(b"\x1b[A\r")
        term.until(b"already running")
        assert calls.read_text().count("install -r") == 2
        term.send(b"?")
        term.until(b"reload all")
        term.until(b"choose a device for one platform")
        term.until(b"android .*Small Phone")
    finally:
        term.finish(b"\x03")
    print("verified interactive and explicit targets, selection, reload, recovery and cleanup")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="teyra-blocked-session-") as tmp:
        blocked_build(Path(sys.argv[1]).resolve(strict=True), Path(tmp))
    with tempfile.TemporaryDirectory(prefix="teyra-session-") as tmp:
        check(Path(sys.argv[1]).resolve(strict=True), Path(tmp))
