"""Exercise native development patches with the real desktop UI provider."""

import argparse
import os
from pathlib import Path
from queue import Empty, Queue
import re
import signal
import subprocess
import tempfile
from threading import Thread
import time


APP = '''import { eprint } from "std/io";
import { Future, sleep } from "std/tasks";
import { Column, Node, Text } from "std/ui";
import { UIApplication, UIApplicationEvent } from "std/ui/application";
import { begin, status } from "./model";

import native fn processId(): int from "c" as "getpid";

let task: Future<null> | null = null;

fn view(): Node => <Column gap={2.0}><Text value="Native HMR"/></Column>;

async fn record(): null {
    while true {
        const id = unsafe processId();
        eprint(`probe|${id}|${status()}`);
        await sleep(90);
    }
}

fn started() {
    begin();
    eprint("probe-started");
    task = record();
}

fn main(): int {
    let app = new UIApplication { title: "Teyra native HMR", view: view };
    app.on(UIApplicationEvent.Started, started);
    return app.start();
}
'''

MODEL = '''import { store } from "std/reactivity";
import { clone } from "std/memory";

struct PatchLayout { value: int; }
struct PatchOwned { label: string; }

const threshold: int = 2;
let live: int = 0;
const retained = store("");

fn calculate(value: int): int => value + 1;

export fn begin() {
    live = 37;
    retained.set("retained");
}

export fn status(): string {
    const state = retained.get();
    return `${calculate(threshold)}|${live}|${state}`;
}
'''


class Session:
    def __init__(self, command, root, log):
        self.queue = Queue()
        self.history = []
        self.log = log
        self.process = subprocess.Popen(
            command, cwd=root, env={**os.environ, "NO_COLOR": "1"},
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, start_new_session=True,
        )
        Thread(target=self.read, daemon=True).start()

    def read(self):
        with self.log.open("w", encoding="utf-8") as log:
            for line in self.process.stdout:
                log.write(line)
                log.flush()
                self.queue.put(line)
        self.queue.put(None)

    def until(self, predicate, timeout=120):
        deadline = time.monotonic() + timeout
        while True:
            try:
                line = self.queue.get(timeout=max(0, deadline - time.monotonic()))
            except Empty:
                raise AssertionError(f"timed out; see {self.log}") from None
            if line is None:
                raise AssertionError(f"process exited; see {self.log}")
            self.history.append(line)
            if predicate(line):
                return line.rstrip()

    def stop(self):
        if self.process.poll() is not None:
            return
        os.killpg(self.process.pid, signal.SIGINT)
        try:
            self.process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            os.killpg(self.process.pid, signal.SIGKILL)
            self.process.wait(timeout=5)

    def expect(self, text, timeout=120):
        return self.until(lambda line: text in line, timeout)

    def resident_patch(self):
        start = len(self.history)
        self.expect("native HMR · applied 1 function")
        phases = "".join(self.history[start:])
        assert "parse edited source" in phases, phases
        assert "load incremental sources" not in phases, phases
        assert "prepare incremental declarations" not in phases, phases

    def state(self, value, pid=None, timeout=120):
        line = self.until(lambda line: line.startswith("probe|") and line.strip().endswith(f"|{value}|37|retained"), timeout)
        actual = re.fullmatch(r"probe\|(\d+)\|.*", line)
        assert actual, line
        if pid is not None:
            assert actual[1] == pid, f"application restarted: {pid} -> {actual[1]}"
        return actual[1]


def edit(path, old, new):
    contents = path.read_text(encoding="utf-8")
    assert old in contents, old
    temporary = path.with_suffix(".saving")
    temporary.write_text(contents.replace(old, new, 1), encoding="utf-8")
    temporary.replace(path)
    return time.monotonic()


def fixture(compiler, root, log):
    (root / "project.json").write_text('{"name":"native-hot-gate","type":"app","entry":"main.te"}\n', encoding="utf-8")
    source = root / "main.te"
    model = root / "model.te"
    source.write_text(APP, encoding="utf-8")
    model.write_text(MODEL, encoding="utf-8")
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3, timeout=240)
        assert not any("preparing checked declarations" in line for line in session.history)
        executable = root / "dist/main"
        inode = executable.stat().st_ino
        edit(model, "=> value + 1;", "{\n    if value > 0 {\n        return value + 8;\n    }\n    return 0;\n}")
        session.resident_patch()
        session.state(10, pid)

        edit(model, "threshold: int = 2", "threshold: int = 25")
        session.resident_patch()
        session.state(33, pid)

        edit(model, "value + 8", '"invalid result"')
        session.expect("kept previous version")
        session.state(33, pid)

        edit(model, '"invalid result"', "value + 6")
        session.resident_patch()
        session.state(31, pid)

        # This batch requires the checked project path and one activation.
        contents = model.read_text(encoding="utf-8")
        changed = (
            contents.replace("live: int = 0", "live: int = 99")
            .replace("value + 6", "value + 10")
            .replace("${calculate(threshold)}", "${calculate(threshold) + 1}")
        )
        edit(model, contents, changed)
        session.expect("native HMR · applied")
        session.state(36, pid)

        # The preceding patch replaced the declaration snapshot and its spans.
        edit(model, "value + 10", "value + 11")
        session.resident_patch()
        session.state(37, pid)

        edit(source, 'value="Native HMR"', 'value="JSX updated"')
        session.expect("JSX reload · sent revision")
        session.state(37, pid)

        # Introduce clone/drop operations for a type that the live executable
        # never instantiated. The patch must bring its own helper definitions.
        contents = model.read_text(encoding="utf-8")
        changed = contents.replace(
            '    const state = retained.get();',
            '    const state = retained.get();\n'
            '    const owned = new PatchOwned { label: "q" };\n'
            '    const copied = clone(owned);',
        ).replace(
            "${calculate(threshold) + 1}",
            "${calculate(threshold) + 1 + copied.label.length}",
        )
        edit(model, contents, changed)
        session.expect("native HMR")
        session.state(38, pid)

        edit(model, "struct PatchLayout { value: int; }", "struct PatchLayout { value: i64; }")
        session.expect("restart required")
        session.state(38, pid)
        assert executable.stat().st_ino == inode, "HMR replaced the running executable"
        assert sum("probe-started" in line for line in session.history) == 1
    finally:
        session.stop()

    model.write_text(MODEL, encoding="utf-8")
    source.write_text(APP, encoding="utf-8")
    cached = Session([str(compiler), "run", "--dev"], root, log.with_stem(log.stem + "-cached"))
    try:
        cached.expect("ready from cache")
        cached.expect("preparing checked declarations")
        cached.expect("native HMR and JSX · watching")
        pid = cached.state(3)
        edit(model, "value + 1", "value + 9")
        cached.resident_patch()
        cached.state(11, pid)
    finally:
        cached.stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="teyra-native-hmr-test-") as directory:
        fixture(args.compiler.resolve(), Path(directory), args.log.resolve())
    print(f"desktop native HMR gate passed ({args.log})")


if __name__ == "__main__":
    main()
