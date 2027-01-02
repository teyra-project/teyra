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
    const _ = retained.set("retained");
}

export fn status(): string {
    const state = retained.get();
    return `${calculate(threshold)}|${live}|${state}`;
}
'''


class Session:
    def __init__(self, command, root, log, **env):
        self.queue = Queue()
        self.history = []
        self.log = log
        self.process = subprocess.Popen(
            command, cwd=root, env={**os.environ, "NO_COLOR": "1", **env},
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

    def sparse_batch(self, expected, phase="prepare incremental declarations"):
        start = len(self.history)
        self.expect(expected)
        phases = "".join(self.history[start:])
        assert phase in phases, phases
        if phase == "check edited default":
            assert "prepare incremental declarations" not in phases, phases
        assert "› check types" not in phases and "› emit LLVM" not in phases, phases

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


def local_helpers_fixture(compiler, root, log):
    """A newly authored private body belongs to the patch image, not the host."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"private-hot","type":"app","entry":"main.te"}\n')
    (root / "main.te").write_text(APP)
    model = root / "model.te"
    model.write_text(MODEL)
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3, timeout=240)
        binary = root / "dist/main"
        inode = binary.stat().st_ino

        def save(old, new, result, slots=1):
            before = len(session.history)
            started = edit(model, old, new)
            message = session.until(lambda line: any(marker in line for marker in (
                "native HMR · applied", "kept previous version", "rebuilding application", "build failed"
            )), timeout=60)
            if slots:
                assert f"native HMR · applied {slots} function" in message, message
            else:
                assert "kept previous version" in message, message
            elapsed = time.monotonic() - started
            session.state(result, pid, timeout=20)
            assert binary.stat().st_ino == inode
            assert not any("› check types" in line or "› emit LLVM" in line for line in session.history[before:])
            print(f"private edit {slots} {result} {elapsed:.4f}", flush=True)

        save("fn calculate(value: int): int => value + 1;",
             "fn stepSize(): int => 4;\n\nfn calculate(value: int): int => value + stepSize();", 6)
        save("=> 4;", "=> 6;", 8)
        save("value + stepSize()", "value + stepSize() * 2", 14)
        save("=> 6;", '=> "invalid";', 14, 0)
        save('=> "invalid";', "=> 7;", 16)
        save("calculate(threshold)", "calculate(threshold) + stepSize()", 23, 2)
        save("=> 7;", "=> 8;", 26, 2)
        save("fn stepSize(): int => 8;",
             "fn baseSize(): int => 8;\nfn stepSize(): int => baseSize() + 1;", 29, 2)
        save("=> 8;", "=> 9;", 32, 2)
        assert sum("probe-started" in line for line in session.history) == 1

        # Turning a local into an escaping function value requires a
        # verified restart from the on-disk program, including prior saves.
        first = len(session.history)
        edit(model, "fn calculate(value: int): int => value + stepSize() * 2;",
             "fn calculate(value: int): int { const read: fn(): int = stepSize; return value + read() * 3; }")
        line = session.until(lambda s: any(marker in s for marker in (
            "native HMR · applied", "kept previous version", "restarted application", "build failed"
        )), timeout=120)
        assert "restarted application" in line, line
        fresh = session.state(42, timeout=30)
        assert fresh != pid and not any("native HMR · applied" in s for s in session.history[first:])
        def hot_after_restart(old, new, value, running):
            edit(model, old, new)
            line = session.until(lambda s: any(marker in s for marker in (
                "native HMR · applied", "kept previous version", "rebuilding application", "build failed"
            )), timeout=60)
            assert "native HMR · applied" in line, line
            session.state(value, running, timeout=20)

        hot_after_restart("=> 9;", "=> 10;", 46, fresh)
        hot_after_restart("baseSize() + 1", "baseSize() + 2", 50, fresh)
        # Reload the relinked catalog from disk, then exercise both newly
        # assigned slots as well as a slot from the first cold compilation.
        session.stop()
        session = Session([str(compiler), "run", "--dev"], root, log.with_suffix(".resumed.log"))
        session.expect("native HMR and JSX · watching", timeout=240)
        resumed = session.state(50, timeout=60)
        hot_after_restart("=> 10;", "=> 11;", 54, resumed)
        hot_after_restart("baseSize() + 2", "baseSize() + 3", 58, resumed)
        hot_after_restart("value + read() * 3", "value + read() * 4", 72, resumed)
    finally:
        session.stop()


def local_rename_fixture(compiler, root, log):
    """A rename must move both direct callers to the same new private definition."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"rename-hot","type":"app","entry":"main.te"}\n')
    (root / "main.te").write_text(APP)
    model = root / "model.te"
    original = MODEL.replace("fn calculate", "// экран\nfn occupied(): int => 1;\nfn calculate").replace(
        "value + 1", "value + occupied()")
    model.write_text(original, encoding="utf-8")
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3, timeout=240)
        binary = root / "dist/main"
        inode = binary.stat().st_ino

        def save(source, result, accepted=True):
            start = len(session.history)
            edit(model, model.read_text(encoding="utf-8"), source)
            message = session.until(lambda line: any(marker in line for marker in (
                "native HMR · applied", "kept previous version", "rebuilding application", "build failed"
            )))
            if accepted:
                assert "native HMR · applied 2 functions" in message, message
                phases = "".join(session.history[start:])
                assert "check affected declarations" in phases, phases
                assert "› check types" not in phases and "› emit LLVM" not in phases, phases
            else:
                assert "kept previous version" in message, message
            session.state(result, pid, timeout=20)
            assert binary.stat().st_ino == inode

        added = original.replace("fn calculate", "fn stepSize(): int => 4;\nfn calculate").replace(
            "value + occupied()", "value + occupied() + stepSize()").replace(
            "calculate(threshold)", "calculate(threshold) + stepSize()")
        save(added, 11)
        save(added.replace("stepSize", "fixedOffset", 2), 11, False)  # stale call in status
        renamed = added.replace("stepSize", "fixedOffset")
        save(renamed, 11)
        save(renamed.replace("fixedOffset", "occupied"), 11, False)
        revised = renamed.replace("=> 4;", "=> 7;")
        save(revised, 17)
        restored = revised.replace("fixedOffset", "stepSize")
        save(restored, 17)
        # Undo both calls and the helper in one save. Reusing the same
        # spelling later must not resurrect its previous machine code.
        save(original, 3)
        save(added, 11)
        save(added.replace("fn stepSize(): int => 4;\n", ""), 11, False)
        save(original, 3)
        save(restored, 17)
        assert sum("probe-started" in line for line in session.history) == 1

        # An original host function is never a patch-local rename candidate.
        edit(model, restored, restored.replace("calculate", "computeValue"))
        message = session.until(lambda line: any(marker in line for marker in (
            "native HMR · applied", "kept previous version", "restarted application", "build failed"
        )))
        assert "restarted application" in message, message
        assert session.state(17, timeout=30) != pid
    finally:
        session.stop()


def relocated_view_fixture(compiler, root, log):
    """The next literal patch must address the already relocated native view."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"moved-jsx","type":"app","entry":"main.te"}\n')
    (root / "model.te").write_text(MODEL)
    source = root / "main.te"
    before = """fn base(): int => 2;

fn number(): int => base();

fn view(): Node => <Text value="Before"/>;

fn observed(): int {
    return match view() {
        Node.Text(item) => number() + (item.value == "After" ? 10 : 0),
        _ => -1,
    };
}"""
    app = APP.replace('fn view(): Node => <Column gap={2.0}><Text value="Native HMR"/></Column>;', before)
    app = app.replace('${status()}', '${observed()}|37|retained')
    source.write_text(app)
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(2, timeout=30)
        # The old caller body has exactly the same size after this edit.
        edit(source, "fn number(): int => base();",
             "fn number(): int => step();\n\nfn step(): int => 3;")
        line = session.until(lambda s: any(marker in s for marker in (
            "native HMR · applied", "kept previous version", "rebuilding application", "build failed"
        )), timeout=45)
        assert "native HMR · applied" in line, line
        session.state(3, pid, timeout=15)
        edit(source, 'value="Before"', 'value="After"')
        session.state(13, pid, timeout=8)
        # A comment containing declaration-like text is still only trivia.
        # A subsequent literal edit must use the freshly relocated JSX key.
        edit(source, "fn view(): Node", "// fn never() => 1;\n\nfn view(): Node")
        session.until(lambda line: "JSX reload · sent" in line or "native HMR · applied" in line,
                      timeout=40)
        session.state(13, pid, timeout=10)
        edit(source, 'value="After"', 'value="Third"')
        session.state(3, pid, timeout=10)
        edit(source, 'value="Third"', 'value="After"')
        session.state(13, pid, timeout=10)
        # A simultaneous logic edit must use native HMR, preserving the
        # text override and correctly rekeying the view below it.
        now = source.read_text()
        changed = now.replace("fn step(): int => 3;", "fn step(): int => 4;")
        edit(source, now, changed.replace("// fn never() => 1;", "/* label */"))
        session.expect("native HMR · applied", timeout=40)
        session.state(14, pid, timeout=10)
        edit(source, 'value="After"', 'value="Final"')
        session.state(4, pid, timeout=10)

        # Extract the JSX into a fresh component, edit only its literal,
        # then fold it back into the live caller. Invalid JSX must never
        # reserve a name or displace the current renderer.
        inline = 'fn view(): Node => <Text value="Final"/>;'
        extracted = ('fn Subtitle(): Node => <Text value="After"/>;\n\n'
                     'fn view(): Node => <Subtitle />;')
        invalid = extracted.replace('"After"', '{missingLabel}')
        inode = (root / "dist/main").stat().st_ino
        edit(source, inline, invalid)
        session.expect("kept previous version", timeout=45)
        session.state(4, pid, timeout=10)
        edit(source, invalid, extracted)
        session.expect("native HMR · applied", timeout=40)
        session.state(14, pid, timeout=10)
        edit(source, 'value="After"', 'value="Short"')
        session.expect("JSX reload · sent", timeout=10)
        session.state(4, pid, timeout=10)
        edit(source, extracted.replace('"After"', '"Short"'), inline.replace('"Final"', '"After"'))
        session.expect("native HMR · applied", timeout=40)
        session.state(14, pid, timeout=10)
        assert (root / "dist/main").stat().st_ino == inode
    finally:
        session.stop()


def saved_view_fixture(compiler, root, log):
    """A renderer captured before a native save must receive the next JSX patch."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"saved-jsx","type":"app","entry":"main.te"}\n')
    (root / "model.te").write_text(MODEL)
    source = root / "main.te"
    before = """fn base(): int => 2;

fn number(): int => base();

fn makeView(): fn(): Node => () => <Text value="Before"/>;

fn observed(node: Node): int {
    return match node {
        Node.Text(item) => number() + (item.value == "After" ? 10 : 0),
        _ => -1,
    };
}

"""
    app = APP.replace("fn view(): Node", before + "fn view(): Node")
    app = app.replace("    while true {", "    const render = makeView();\n    while true {")
    app = app.replace("        const id = unsafe processId();",
                      "        const fresh = makeView();\n        const id = unsafe processId();")
    app = app.replace('${status()}', '${observed(render()) * 100 + observed(fresh())}|37|retained')
    source.write_text(app)
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(202, timeout=30)
        edit(source, "fn number(): int => base();",
             "fn number(): int => step();\n\nfn step(): int => 3;")
        session.until(lambda line: "native HMR · applied" in line or "restarted application" in line,
                      timeout=60)
        session.state(303, pid, timeout=20)
        edit(source, 'value="Before"', 'value="After"')
        session.state(1313, pid, timeout=6)
        edit(source, 'value="After"', 'value="Before"')
        session.state(303, pid, timeout=6)
        # Also verify an edit carried across a later native save, when
        # the JSX overlay is cleared. The original closure cannot adopt
        # another compiled fallback value by replacing just its factory.
        edit(source, 'value="Before"', 'value="After"')
        session.state(1313, pid, timeout=6)
        edit(source, "fn step(): int => 3;", "fn step(): int => 5;")
        current = session.state(1515, timeout=70)
        edit(source, 'value="After"', 'value="Before"')
        session.state(505, current, timeout=10)
    finally:
        session.stop()


def imported_view_fixture(compiler, root, log):
    """Changing one existing import may shift later bind sites and JSX keys."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"hot-names","type":"app","entry":"main.te"}\n')
    (root / "values.te").write_text(
        'export fn amount(): int => 1;\nexport fn bonus(): int => 8;\n'
        'export fn extra(): int => 2;\nfn hidden(): int => 90;\n')
    # New targets are linked at startup through a different module.
    (root / "award.te").write_text('export fn points(): int => 7;\n')
    app = ('import { points } from "./award";\nimport { bonus, extra } from "./values";\n' + APP).replace(
        '{ Column, Node, Text }', '{ Column, Node, Text, Row }').replace(
        '<Column gap={2.0}><Text value="Native HMR"/></Column>',
        '<Row gap={2.0}><Text value="Native HMR"/></Row>').replace(
        '    begin();', '    if points() + bonus() + extra() != 17 { panic("bad seed"); }\n    begin();')
    (root / "main.te").write_text(app)
    model = root / "model.te"
    # Move a named import above a live store, whose generated identity
    # and retained contents must survive both directions of the edit.
    reward = root / "reward.te"
    baseline = ('import { store } from "std/reactivity";\n'
                'const saved = store(0);\n'
                'export fn prime() { const _ = saved.set(7); }\n'
                'export fn earned(): int => saved.get() - 7;\n')
    reward.write_text(baseline)
    code = ('import { prime, earned } from "./reward";\nimport { amount } from "./values";\n'
            'import { Column, Node, Text } from "std/ui";\n' + MODEL).replace(
        'live = 37;', 'live = 37; prime();')
    code = code.replace("fn calculate", """fn content(): Node => <Column><Text value="Total"/></Column>;

fn layout(): int {
    return match content() {
        Node.Column(_) => 0,
        _ => 100,
    };
}

fn calculate""").replace("value + 1;", "value + amount() + earned() + layout();")
    model.write_text(code)
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3, timeout=30)
        inode = (root / "dist/main").stat().st_ino

        def save(source, expected, valid=True):
            first = len(session.history)
            edit(model, model.read_text(), source)
            event = session.until(lambda line: any(marker in line for marker in (
                "native HMR · applied", "kept previous version", "rebuilding application", "build failed"
            )), timeout=60)
            if valid:
                assert "native HMR · applied" in event, event
                assert not any("› check types" in s or "› emit LLVM" in s for s in session.history[first:])
            else:
                assert "kept previous version" in event, event
            session.state(expected, pid, timeout=20)
            assert (root / "dist/main").stat().st_ino == inode

        named = code.replace("{ amount }", "{ amount, bonus }").replace(" + layout();", " + bonus() + layout();")
        save(named, 11)
        save(named.replace("bonus", "hidden"), 11, False)
        row = named.replace("Node, Text }", "Node, Text, Row }").replace("<Column>", "<Row>").replace(
            "</Column>", "</Row>")
        save(row, 111)
        save(row.replace("{ amount, bonus }", "{ amount }"), 111, False)
        save(row.replace("{ amount, bonus }", "{ amount }").replace(" + bonus()", ""), 103)
        group = named.replace("amount, bonus", "amount, bonus, extra").replace("+ bonus()", "+ bonus() + extra()")
        save(group, 13)
        save(group.replace("bonus, extra", "bonus, bonus"), 13, False)
        save(group.replace("amount, bonus, extra", "amount, hidden, extra"), 13, False)
        save(code, 3)
        statement = 'import { points } from "./award";\n'
        model = reward
        line = baseline.replace(" - 7;", " - 7 + points();")
        save(statement + line, 10)
        save(baseline, 3)
        save(line.replace("const saved", statement + "const saved"), 10)
        save(baseline, 3)
    finally:
        session.stop()


def fixture(compiler, root, log):
    (root / "project.json").write_text('{"name":"native-hot-gate","type":"app","entry":"main.te"}\n', encoding="utf-8")
    source = root / "main.te"
    model = root / "model.te"
    offset = root / "offset.te"
    initial = 'import { offset } from "./offset";\n' + MODEL.replace(
        "calculate(threshold)", "calculate(threshold + offset())"
    ).replace("    const state = retained.get();", """    const state = retained.get();
    const adjust = (n: int): int => n + 0;""").replace("|${live}|", "|${adjust(live)}|")
    offset.write_text("export fn offset(amount: int = 0): int => amount + 0;\n", encoding="utf-8")
    source.write_text(APP, encoding="utf-8")
    model.write_text(initial, encoding="utf-8")
    session = Session([str(compiler), "run", "--dev"], root, log)
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3, timeout=240)
        assert not any("preparing checked declarations" in line for line in session.history)
        executable = root / "dist/main"
        inode = executable.stat().st_ino
        # A retained function with a closure and a non-primitive callee must
        # use the sparse pass, even though it is outside the scalar shortlist.
        edit(model, "n + 0", "n + 2")
        session.resident_patch()
        session.expect(f"probe|{pid}|3|39|retained")
        edit(model, "n + 2", "n + 0")
        session.resident_patch()
        session.state(3, pid)

        # The default is evaluated in a different module. Commit the callee
        # and all its live callers together, then edit just the callee.
        edit(offset, "amount: int = 0", "amount: int = 4")
        session.sparse_batch("native HMR · applied 2 functions", "check edited default")
        session.state(7, pid)
        edit(offset, "amount: int = 4", "amount: int = 104")
        session.sparse_batch("native HMR · applied 2 functions", "check edited default")
        session.state(107, pid)
        edit(offset, "amount: int = 104", 'amount: int = "bad"')
        session.expect("kept previous version")
        session.state(107, pid)
        edit(offset, 'amount: int = "bad"', "amount: int = 109")
        session.sparse_batch("native HMR · applied 2 functions", "check edited default")
        session.state(112, pid)
        edit(offset, "amount + 0", "amount + 3")
        session.resident_patch()
        session.state(115, pid)
        edit(offset, "amount: int = 109", "amount: int = 4")
        session.sparse_batch("native HMR · applied 2 functions", "check edited default")
        session.state(10, pid)
        edit(offset, "amount: int = 4): int => amount + 3", "amount: int = 0): int => amount + 0")
        session.sparse_batch("native HMR · applied 2 functions")
        session.state(3, pid)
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
            .replace("${calculate(threshold + offset())}", "${calculate(threshold + offset()) + 1}")
        )
        edit(model, contents, changed)
        session.expect("native HMR · applied")
        session.state(36, pid)

        # The preceding patch replaced the declaration snapshot and its spans.
        edit(model, "value + 10", "value + 11")
        session.resident_patch()
        session.state(37, pid)

        # A rejected batch must keep *both* old buffers. Fix only the
        # invalid file and check that the other edit is still applied.
        edit(model, "value + 11", '"bad batch"')
        edit(offset, "amount + 0", "amount + 2")
        session.expect("kept previous version")
        session.state(37, pid)
        edit(model, '"bad batch"', "value + 12")
        session.expect("native HMR · applied 2 functions")
        session.state(40, pid)
        edit(offset, "amount + 2", "amount + 0")
        session.resident_patch()
        session.state(38, pid)
        edit(model, "value + 12", "value + 11")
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
            "${calculate(threshold + offset()) + 1}",
            "${calculate(threshold + offset()) + 1 + copied.label.length}",
        )
        edit(model, contents, changed)
        session.expect("native HMR")
        session.state(38, pid)

        assert executable.stat().st_ino == inode, "HMR replaced the running executable"
        assert sum("probe-started" in line for line in session.history) == 1
    finally:
        session.stop()

    model.write_text(initial, encoding="utf-8")
    source.write_text(APP, encoding="utf-8")
    cached = Session([str(compiler), "run", "--dev"], root, log.with_stem(log.stem + "-cached"))
    try:
        cached.expect("ready from cache")
        cached.expect("preparing checked declarations")
        cached.expect("native HMR and JSX · watching")
        pid = cached.state(3)
        edit(model, "n + 0", "n + 1")
        cached.resident_patch()
        cached.expect(f"probe|{pid}|3|38|retained")
        edit(model, "n + 1", "n + 0")
        cached.resident_patch()
        cached.state(3, pid)
        edit(model, "value + 1", "value + 9")
        cached.resident_patch()
        cached.state(11, pid)
        edit(offset, "amount: int = 0", "amount: int = 409")
        cached.sparse_batch("native HMR · applied 2 functions", "check edited default")
        cached.state(420, pid)
        edit(model, "n + 0", "n + 1")
        cached.resident_patch()
        cached.expect(f"probe|{pid}|420|38|retained")
        # Invalid ABI edits must never take down the last checked process.
        edit(offset, "amount: int = 409", "amount: int, required: int")
        cached.expect("kept previous version")
        cached.expect(f"probe|{pid}|420|38|retained")
        assert executable.stat().st_ino == inode
        edit(offset, "amount: int, required: int", "amount: int = 409, extra: int = 2")
        cached.expect("rebuilding application with cached objects")
        cached.expect("restarted application")
        restarted = cached.until(lambda line: line.startswith("probe|") and "|420|38|retained" in line)
        next_pid = restarted.split("|")[1]
        assert next_pid != pid and executable.stat().st_ino != inode
        edit(model, "n + 1", "n + 0")
        cached.resident_patch()
        cached.state(420, next_pid)
        # A layout change must rebuild too. A second edit is hot again.
        edit(model, "struct PatchLayout { value: int; }", "struct PatchLayout { value: i64; }")
        cached.expect("restarted application")
        last_pid = cached.state(420)
        assert last_pid != next_pid
        edit(model, "value + 9", "value + 10")
        cached.resident_patch()
        cached.state(421, last_pid)
        assert sum("probe-started" in line for line in cached.history) == 3
        # An unavailable old path does not mean the current import graph is
        # broken. Resolve again when an edit moved both file and import.
        moved = root / "moved.te"
        offset.rename(moved)
        edit(model, '"./offset"', '"./moved"')
        cached.expect("restarted application")
        moved_pid = cached.state(421)
        assert moved_pid != last_pid
        # Saving an import before its file exists must leave the child alive.
        # Creating just the missing file needs to wake the same watch session.
        edit(model, '"./moved"', '"./new-offset"')
        cached.expect("kept previous version")
        cached.state(421, moved_pid)
        (root / "new-offset.te").write_text(
            moved.read_text(encoding="utf-8").replace("= 409", "= 419"), encoding="utf-8"
        )
        cached.expect("restarted application")
        final_pid = cached.state(431)
        assert final_pid != moved_pid
        edit(model, "value + 10", "value + 11")
        cached.resident_patch()
        cached.state(432, final_pid)
    finally:
        cached.stop()


def loader_fixture(compiler, root, log):
    """Exercise the actual host acknowledgment, including a failed load."""
    root.mkdir()
    (root / "project.json").write_text('{"name":"loader-gate","type":"app","entry":"main.te"}\n')
    (root / "main.te").write_text(APP)
    model = root / "model.te"
    model.write_text(MODEL)
    driver = root / "fixture-clang"
    driver.write_text('''#!/usr/bin/env python3
import os
from pathlib import Path
import subprocess
import sys

args = sys.argv[1:]
flag = Path(__file__).with_name("next-image")
if not flag.exists() or not any(Path(arg).name == "patch.ll" for arg in args):
    os.execvp("clang", ["clang", *args])
subprocess.run(["clang", *args], check=True)
image = Path(args[args.index("-o") + 1])
assert image.name.startswith("image-") and str(image.with_name("patch.ll")) in args
if flag.read_text() == "invalid":
    # A loadable library without a patch identity is rejected by the host.
    mode = "-dynamiclib" if sys.platform == "darwin" else "-shared"
    subprocess.run(["clang", mode, "-fPIC", "-x", "c", "-", "-o", image],
                   input=b"int fixture(void) { return 0; }", check=True)
else:
    # A linked image unavailable to the loader requests a fresh executable.
    image.unlink()
flag.unlink()
''')
    driver.chmod(0o755)
    session = Session([str(compiler), "run", "--dev"], root, log, TEYRA_CLANG=str(driver))
    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(3)
        flag = root / "next-image"
        flag.write_text("invalid")
        edit(model, "value + 1", "value + 2")
        session.expect("kept previous version")
        session.expect("invalid native patch identity")
        session.state(3, pid)
        flag.write_text("unavailable")
        edit(model, "value + 2", "value + 3")
        session.expect("rebuilding application with cached objects")
        session.expect("restarted application")
        next_pid = session.state(5)
        assert next_pid != pid and not flag.exists()
        edit(model, "value + 3", "value + 4")
        session.resident_patch()
        session.state(6, next_pid)
        # Previous body edits only exist in the running app. A relink must
        # refresh the dispatch ABI and keep subsequent edits hot.
        for old, new, expected in [
            ("value: int): int => value + 4;", "value: int, x: int = 5): int => value + x;", 7),
            ("x: int = 5): int => value + x + 1;", "x: int = 5, y: int = 6): int => value + x + y;", 13),
        ]:
            start = len(session.history)
            edit(model, old, new)
            session.expect("restarted application")
            phases = "".join(session.history[start:])
            assert "compile and relink affected code" in phases, phases
            assert "› check types" not in phases and "› emit LLVM" not in phases, phases
            fresh_pid = session.state(expected)
            assert fresh_pid != next_pid
            next_pid = fresh_pid
            edit(model, new, new[:-1] + " + 1;")
            session.resident_patch()
            session.state(expected + 1, next_pid)
    finally:
        session.stop()


def oversized_fixture(compiler, root, log):
    """Saving more than a live patch allows still reuses the executable's disk plan."""
    def total(items):
        if len(items) == 1:
            return items[0]
        mid = len(items) // 2
        return f"({total(items[:mid])} + {total(items[mid:])})"

    def functions(number):
        names = [f"item{i}()" for i in range(257)]
        return "".join(f"fn {name}: int => {number};\n" for name in names) + (
            f"export fn amount(): int => {total(names)};\n"
        )

    root.mkdir()
    (root / "project.json").write_text('{"name":"oversized-gate","type":"app","entry":"main.te"}\n')
    (root / "main.te").write_text(APP)
    big = root / "amount.te"
    big.write_text(functions(1))
    model = root / "model.te"
    imports = 'import { amount } from "./amount";\n'
    modules = [root / f"part{i}.te" for i in range(33)]
    for path in modules:
        imports += f'import {{ {path.stem} }} from "./{path.stem}";\n'
        path.write_text(f"export fn {path.stem}(): int => 1;\n")
    expression = total([f"{p.stem}()" for p in modules])
    model.write_text(imports + MODEL.replace("value + 1;", f"value + amount() + {expression} + 1;"))
    session = Session([str(compiler), "run", "--dev"], root, log)

    def restart(expected, previous):
        start = len(session.history)
        session.expect("restarted application", timeout=240)
        phases = "".join(session.history[start:])
        assert "compile and relink affected code" in phases, phases
        assert "› check types" not in phases and "› emit LLVM" not in phases, phases
        assert re.search(r"native · \d+ objects? to compile, [1-9]\d* reused", phases), phases
        pid = session.state(expected)
        assert pid != previous
        return pid

    try:
        session.expect("native HMR and JSX · watching", timeout=240)
        pid = session.state(293)
        edit(big, functions(1), functions(2))
        pid = restart(550, pid)
        edit(model, " + 1;", " + 2;")
        session.expect("native HMR · applied")
        session.state(551, pid)
        # Present a single save to the watcher regardless of disk speed.
        for path in modules:
            path.with_suffix(".saving").write_text(f"export fn {path.stem}(): int => 2;\n")
        session.process.send_signal(signal.SIGSTOP)
        try:
            for path in modules:
                path.with_suffix(".saving").replace(path)
        finally:
            session.process.send_signal(signal.SIGCONT)
        # The preceding live-only change must also be present after relinking.
        pid = restart(584, pid)
        edit(model, " + 2;", " + 3;")
        session.expect("native HMR · applied")
        session.state(585, pid)
    finally:
        session.stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="teyra-native-hmr-test-") as directory:
        fixture(args.compiler.resolve(), Path(directory), args.log.resolve())
        local_helpers_fixture(args.compiler.resolve(), Path(directory) / "locals",
                              args.log.resolve().with_stem(args.log.stem + "-locals"))
        local_rename_fixture(args.compiler.resolve(), Path(directory) / "rename",
                             args.log.resolve().with_stem(args.log.stem + "-rename"))
        relocated_view_fixture(args.compiler.resolve(), Path(directory) / "moved",
                               args.log.resolve().with_stem(args.log.stem + "-moved"))
        saved_view_fixture(args.compiler.resolve(), Path(directory) / "saved",
                           args.log.resolve().with_stem(args.log.stem + "-saved"))
        imported_view_fixture(args.compiler.resolve(), Path(directory) / "imports",
                              args.log.resolve().with_stem(args.log.stem + "-imports"))
        loader_fixture(args.compiler.resolve(), Path(directory) / "loader",
                       args.log.resolve().with_stem(args.log.stem + "-loader"))
        oversized_fixture(args.compiler.resolve(), Path(directory) / "oversized",
                          args.log.resolve().with_stem(args.log.stem + "-oversized"))
    print(f"desktop native HMR gate passed ({args.log})")


if __name__ == "__main__":
    main()
