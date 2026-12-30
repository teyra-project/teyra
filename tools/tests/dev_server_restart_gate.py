#!/usr/bin/env python3
"""A dev server survives a rejected save and restarts after a valid edit."""

import json
import os
from pathlib import Path
from queue import Empty, Queue
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import time


SOURCE = """import { eprint } from "std/io";
import { sleep } from "std/tasks";

fn message(): string => "server-one";

async fn main(): int {
    while true {
        eprint(message());
        await sleep(150);
    }
}
"""


def exercise(compiler, folder, supervised=False):
    (folder / "project.json").write_text(json.dumps({
        "name": "dev-server", "type": "server", "entry": "main.te"
    }))
    main = folder / "main.te"
    main.write_text(SOURCE)
    command = [compiler, "run", "--dev"]
    if supervised:
        command.extend(["--session-child", str(folder), "--target", "host"])
    env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain", "TEYRA_DEV_TRACE": "1"}
    proc = subprocess.Popen(command, cwd=folder, env=env, start_new_session=True,
                            stdin=subprocess.PIPE if supervised else subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    events = Queue()
    history = []

    def read():
        for line in proc.stdout:
            events.put(line)
        events.put(None)

    def expect(marker, timeout=120):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                event = events.get(timeout=0.5)
            except Empty:
                continue
            if event is None:
                break
            history.append(event)
            if marker in event:
                return
        raise AssertionError((marker, "".join(history[-35:])))

    reader = Thread(target=read, daemon=True)
    reader.start()
    try:
        expect("server-one")
        if supervised:
            # Exercise the same controlled watch loop used on Windows.
            # Manual reload has no changed file or changed-path label.
            proc.stdin.write("r")
            proc.stdin.flush()
            expect("started ")
            expect("server-one")
            proc.stdin.close()
            assert proc.wait(timeout=10) == 0, history[-35:]
            return
        main.write_text(SOURCE.replace('"server-one"', '42'))
        expect("build failed")
        expect("server-one")
        main.write_text(SOURCE.replace("server-one", "server-two"))
        expect("server-two")
        assert "check edited function" in "".join(history), history[-35:]
        assert "reused project graph and types" in "".join(history), history[-35:]
        main.write_text(SOURCE.replace("message()", "otherMessage()").replace("server-one", "server-three"))
        expect("server-three")
        expect("server-three")
        main.write_text('fn main(): int => 7;\n')
        expect("started ")
        assert proc.wait(timeout=10) == 7, history[-35:]
    finally:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGTERM)
            proc.wait(timeout=10)
        reader.join(timeout=5)
    main.write_text("fn main(): int => missingName;\n")
    result = subprocess.run(command, cwd=folder, env=env, text=True, capture_output=True, timeout=60)
    assert result.returncode != 0 and "main.te:" in result.stderr, result


if __name__ == "__main__":
    if sys.platform not in ("darwin", "linux") or len(sys.argv) != 2:
        sys.exit("usage on macOS or Linux: dev_server_restart_gate.py /path/to/teyra")
    with TemporaryDirectory(prefix="teyra-server-gate-") as root:
        exercise(Path(sys.argv[1]).resolve(), Path(root))
        exercise(Path(sys.argv[1]).resolve(), Path(root), supervised=True)
    print("automatic server restart gate passed")
