"""Opt-in macOS gate. Use an isolated app and a newly allocated simulator."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import uuid

from dev_session_gate import Console


def sim(*args, timeout=60):
    return subprocess.check_output(
        ["/usr/bin/xcrun", "simctl", *args], text=True, timeout=timeout
    ).strip()


def running_pid(device, bundle):
    rows = sim("spawn", device, "launchctl", "list")
    matches = [int(row.split()[0]) for row in rows.splitlines()
               if bundle in row and row.split()[0].isdigit()]
    assert len(matches) == 1, ("no unique iOS process", matches)
    return matches[0]


def both(term, desktop, mobile, timeout=240):
    # The runners start concurrently. Either one can become ready first.
    cursor = term.cursor
    term.until(desktop, timeout)
    first = term.cursor
    term.cursor = cursor
    term.until(mobile, timeout)
    term.cursor = max(first, term.cursor)


def choose_simulator(term, name):
    # Never press Enter based solely on list order. The highlighted row
    # must contain this test's unique simulator name, even after scrolling.
    term.send(b"S")
    total = None
    while True:
        begin = term.cursor
        term.until(rb"\x1b\[\?7h", 25)
        page = term.log[begin:term.cursor]
        position = re.search(rb"Select device\s+(\d+)/(\d+)", page)
        assert position, "expected a complete device picker page"
        index, size = map(int, position.groups())
        if total is None:
            total = size
        assert size == total
        if ("› " + name + " ·").encode() in page:
            term.send(b"\r")
            return
        assert index < size, "temporary simulator not listed, refusing to select another"
        term.send(b"\x1b[B")


def exercise(cli, folder, device, picker_name):
    name = "session" + uuid.uuid4().hex[:8]
    subprocess.run([cli, "create", name, "--type", "ui", "--platforms", "macos,ios"],
                   cwd=folder, check=True, timeout=20, capture_output=True)
    root = folder / name
    bundle = "dev.teyra.app." + name
    main = root / "src/main.te"
    main.write_text('''import { runUiApplication } from "std/ui/application";
import { application } from "./application";
import { toString } from "std/text";
import { eprint } from "std/io";
import native fn pid(): int from "c" as "getpid";

fn main(): int {
    eprint("desktop-start ready pid=" + toString(unsafe pid()) + ".");
    return runUiApplication(application());
}
''')
    env = dict(os.environ, NO_COLOR="1", TERM="xterm-256color",
               TEYRA_BUILD_PROGRESS="plain")
    options = [] if picker_name else ["--target", "desktop,ios-simulator", "--device", device]
    term = Console(cli, root, env, options)
    desktop = rb"\[desktop\].*native HMR and JSX .*watching"
    mobile = rb"\[ios-simulator[^\]]*\].*JSX reload .*watching"

    def pids():
        return re.findall(rb"desktop-start ready pid=(\d+)\.", term.log)

    try:
        if picker_name:
            term.until(desktop, 180)
            choose_simulator(term, picker_name)
            term.until(mobile, 240)
        else:
            both(term, desktop, mobile)
        if not pids():
            term.until(rb"desktop-start ready pid=\d+\.", 15)
        original = running_pid(device, bundle)
        assert len(pids()) == 1
        print("Desktop and iOS processes ready", flush=True)
        screen = root / "src/screens/home/view/screen.te"
        source = screen.read_text()
        assert "size={28.0}" in source
        screen.write_text(source.replace("size={28.0}", "size={32.0}"))
        both(term, rb"\[desktop\].*JSX reload .*sent revision",
             rb"\[ios-simulator[^\]]*\].*JSX reload .*sent revision", 20)
        assert len(pids()) == 1 and running_pid(device, bundle) == original
        print("Both targets received the JSX edit without restarting", flush=True)
        term.send(b"r")
        both(term, rb"desktop-start ready pid=\d+\.", b"reloaded installed application", 90)
        assert len(pids()) == 2 and len(set(pids())) == 2
        assert running_pid(device, bundle) != original
        print("One reload restarted both applications", flush=True)
    except Exception:
        print(term.log[-2500:].decode(errors="replace"), flush=True)
        raise
    finally:
        term.finish()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--runtime", required=True, help="Installed iOS runtime identifier")
    parser.add_argument("--model", required=True, help="Supported iPhone device type identifier")
    parser.add_argument("--picker", action="store_true", help="Use Shift+S and the arrow keys")
    args = parser.parse_args()
    cli = args.compiler.resolve(strict=True)
    name = "Teyra session test " + uuid.uuid4().hex[:10]
    # simctl create returns the UDID of a new simulator. Never accept the
    # ID of a user's device as a test destination or cleanup parameter.
    device = str(uuid.UUID(sim("create", name, args.model, args.runtime))).upper()
    try:
        with tempfile.TemporaryDirectory(prefix="teyra-ios-session-") as tmp:
            exercise(cli, Path(tmp), device, name if args.picker else None)
    finally:
        subprocess.run(["/usr/bin/xcrun", "simctl", "shutdown", device],
                       capture_output=True, timeout=90)
        sim("delete", device, timeout=120)
        devices = json.loads(sim("list", "devices", "--json"))["devices"]
        assert not any(row["udid"].upper() == device for group in devices.values() for row in group)
        print("Temporary simulator removed", flush=True)


if __name__ == "__main__":
    main()
