#!/usr/bin/env python3
"""Exercise edits across callable and initializer boundaries through the public CLI."""

import json
from hashlib import sha256
import os
from pathlib import Path
import shlex
import shutil
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

from dev_function_incremental_gate import run


def replace(path, old, new):
    text = path.read_text()
    assert text.count(old) == 1, old
    path.write_text(text.replace(old, new))


def first_tool_query(compiler, root):
    # Model Xcode initializing its tool cache on the very first --version.
    # Genuine version changes, including persistent stderr, still invalidate.
    actual = shutil.which(os.environ.get("TEYRA_CLANG") or "clang")
    assert actual
    shim = root / "test-clang"
    shim.write_text("""#!/bin/sh
if [ "$1" = "--version" ]; then
    if [ ! -f "$0.started" ]; then
        echo 'first run setup' >&2
        : > "$0.started"
    fi
    if [ -f "$0.note" ]; then cat "$0.note" >&2; fi
    if [ -f "$0.version" ]; then cat "$0.version"; fi
elif [ -f "$0.fail" ]; then
    case " $* " in
        *"/linked-program "*) : > "$0.link"; exit 71 ;;
        *"/function-"*".ll "*) ;;
        *" -o "*) exit 71 ;;
    esac
fi
exec """ + shlex.quote(actual) + ' "$@"\n')
    shim.chmod(0o700)
    (root / "project.json").write_text(json.dumps({"name": "tool-version", "type": "app", "entry": "main.te"}))
    main = root / "main.te"
    main.write_text('import { print } from "std/io";\n'
                    'fn amount(n: int = 5): int => n;\n'
                    'fn main(): int { print(amount()); return 0; }\n')
    with patch.dict(os.environ, {"TEYRA_CLANG": str(shim)}):
        command = ("run", "--dev", "--split-ir", "2")
        assert run(compiler, root, *command).stdout.splitlines() == ["5"]
        assert (root / "test-clang.started").is_file()
        replace(main, "int = 5", "int = 12")
        edited = run(compiler, root, *command)
        assert edited.stdout.splitlines() == ["12"], edited.stdout
        assert " · 2 definitions" in edited.stderr and "› check types" not in edited.stderr, edited.stderr
        assert "ready from cache" in run(compiler, root, *command).stderr
        # Index encoding overlaps the linker. Failed links and any subsequent
        # full-build retry must not replace the runnable revision or its plan.
        cache = root / ".teyra" / "build"
        plan, = cache.glob("functions-*/plan.json")
        receipt, = cache.glob("dev-*.receipt")

        def published():
            inputs = [root / "dist" / "main", receipt, *plan.parent.iterdir()]
            return {p: sha256(p.read_bytes()).digest() for p in inputs if p.is_file()}

        previous = published()
        reject = root / "test-clang.fail"
        reject.touch()
        replace(main, "int = 12", "int = 17")
        run(compiler, root, *command, success=False)
        assert (root / "test-clang.link").is_file()
        assert published() == previous
        assert not list(cache.glob(".tmp-function-*"))
        reject.unlink()
        replace(main, "int = 17", "int = 12")
        restored = run(compiler, root, *command)
        assert "ready from cache" in restored.stderr and restored.stdout.splitlines() == ["12"]
        replace(main, "int = 12", "int = 18")
        recovered = run(compiler, root, *command)
        assert " · 2 definitions" in recovered.stderr and recovered.stdout.splitlines() == ["18"]
        for suffix in ("note", "version"):
            (root / ("test-clang." + suffix)).write_text("new tool identity\n")
            updated = run(compiler, root, *command)
            assert "› check types" in updated.stderr and "ready from cache" not in updated.stderr, updated.stderr
            assert "ready from cache" in run(compiler, root, *command).stderr


def exercise(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "revision", "type": "app", "entry": "main.te"}))
    main = root / "main.te"
    main.write_text('''import { print } from "std/io";
import { label, View } from "./model";
import { render } from "./screen";

fn main(): int {
    print(render());
    print(label);
    const view = new View {};
    print(view.seconds);
    return 0;
}
''')
    model = root / "model.te"
    model.write_text('''export const label = "first";
export struct View {
    seconds: int = 60;
}

export fn period(value: int): int => value * 2;
''')
    screen = root / "screen.te"
    screen.write_text('''import { period } from "./model";
fn apply(callback: fn(int): int): int => callback(6);

export fn render(): int {
    return apply((value: int): int => period(value) + 1);
}
''')
    command = ("run", "--dev", "--split-ir", "2")

    def check(lines, count=None):
        result = run(compiler, root, *command)
        assert result.stdout.splitlines() == lines, result.stdout + result.stderr
        if count is None:
            assert "› check types" in result.stderr, result.stderr
            return
        assert f" · {count} definition" in result.stderr, result.stderr
        assert "› check types" not in result.stderr and "› partition LLVM" not in result.stderr, result.stderr

    check(["13", "first", "60"])
    replace(model, "value * 2", "value * 3")
    check(["19", "first", "60"], 1)
    replace(screen, "period(value) + 1", "period(value) + 10")
    check(["28", "first", "60"], 1)
    replace(model, '"first"', '"second label"')
    check(["28", "second label", "60"], 1)

    # Both an already patched caller in another module and its private
    # closure must start passing the new argument, including its default.
    replace(model, "period(value: int): int => value * 3",
            "period(value: int, add: int = 5): int => value * 3 + add")
    check(["33", "second label", "60"], 2)
    replace(model, "add: int = 5", "add: int = 9")
    check(["37", "second label", "60"], 2)
    replace(model, "seconds: int = 60", "seconds: int = 777")
    check(["37", "second label", "777"], 1)
    replace(model, '"second label"', '"third"')
    replace(model, "seconds: int = 777", "seconds: int = 45")
    replace(screen, "period(value) + 10", "period(value) + 100")
    check(["127", "third", "45"], 3)
    saved, = (root / ".teyra" / "build").glob("functions-*/plan.json")
    previous = saved.read_bytes()
    program = root / "dist" / "main"
    good = program.read_bytes()
    replace(model, "add: int = 9", "add: int")
    invalid = run(compiler, root, *command, success=False)
    assert "screen.te" in invalid.stderr and "› check types" not in invalid.stderr, invalid.stderr
    assert previous == saved.read_bytes() and program.read_bytes() == good
    replace(model, "add: int", "add: int = 11")
    check(["129", "third", "45"], 2)
    assert "ready from cache" in run(compiler, root, *command).stderr

    # A damaged type or reference proof must never be consumed.
    plan = json.loads(saved.read_text())
    (saved.parent / (plan["index"] + ".idx")).write_bytes(b"broken")
    replace(model, '"third"', '"recovered"')
    check(["129", "recovered", "45"])
    replace(model, "seconds: int = 45", "seconds: int = 15")
    check(["129", "recovered", "15"], 1)


def inferred_contracts(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "chain", "type": "app", "entry": "main.te"}))
    main = root / "main.te"
    main.write_text('''import { print } from "std/io";
import { output, initial } from "./model";

fn source() => 42;

fn relay() => source();

fn display(): int {
    if initial(0) != 0 {
        return 1;
    }
    print(relay());
    print(output());
    return 0;
}

fn main(): int => display();
''')
    model = root / "model.te"
    model.write_text('''fn extra(): int => 5;

export fn initial(amount: int = 7): int => amount;

export fn output(): int => initial() + extra();
''')
    command = ("run", "--dev", "--split-ir", "2")
    assert run(compiler, root, *command).stdout.splitlines() == ["42", "12"]

    def change(path, old, new, count, first, last):
        replace(path, old, new)
        result = run(compiler, root, *command)
        assert result.stdout.splitlines() == [first, last], result.stdout + result.stderr
        assert f" · {count} definition" in result.stderr and "› check types" not in result.stderr, result.stderr

    # Type changes travel through relay and stop at the declared result of display.
    change(main, "42", '"red"', 3, "red", "12")
    change(main, '"red"', '"blue"', 1, "blue", "12")
    change(main, "fn source()", "fn source(value: int = 1)", 2, "blue", "12")
    # display supplies an explicit argument and must stay cached.
    change(model, "amount: int = 7", "amount: int = 10", 2, "blue", "15")
    # Introduce a default, then replace the owner body without touching its
    # header. A later edit to extra must still invalidate output and display.
    change(model, "output(): int => initial() + extra()", "output(step: int = extra()): int => step + 7", 2, "blue", "12")
    change(model, "step + 7", "step + 17", 1, "blue", "22")
    change(model, "extra(): int => 5", "extra(add: int = 4): int => 5 + add", 3, "blue", "26")
    change(model, "add: int = 4", "add: int = 9", 3, "blue", "31")


def borrowed_result(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "refs", "type": "app", "entry": "main.te"}))
    (root / "data.te").write_text('''export struct Collection { values: int[]; }
export fn first(data: &Collection): &int => &data.values[0];
''')
    main = root / "main.te"
    main.write_text('''import { Collection, first } from "./data";
import { print } from "std/io";

fn use(data: &mut Collection): int {
    const value = first(data);
    return value + 1;
}

fn main(): int {
    let data = new Collection { values: [7] };
    data.values.push(8);
    print(use(data));
    return 0;
}
''')
    command = ("run", "--dev", "--split-ir", "2")
    assert run(compiler, root, *command).stdout.splitlines() == ["8"]
    replace(main, "value + 1", "value + 2")
    result = run(compiler, root, *command)
    assert " · 1 definition" in result.stderr and result.stdout.splitlines() == ["9"]
    previous = (root / "dist" / "main").read_bytes()
    # Both dependencies are already linked. The cached return summary of
    # first must keep the borrow live until its final read in use.
    replace(main, "return value + 2;", "data.values.push(9); return value + 2;")
    invalid = run(compiler, root, *command, success=False)
    assert "cannot activate an exclusive reference" in invalid.stderr, invalid.stderr
    assert "main.te:6:5:" in invalid.stderr and "› check types" not in invalid.stderr, invalid.stderr
    assert previous == (root / "dist" / "main").read_bytes()
    replace(main, "data.values.push(9); return value + 2;", "return value + 4;")
    result = run(compiler, root, *command)
    assert " · 1 definition" in result.stderr and result.stdout.splitlines() == ["11"]


def concrete_method(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "method", "type": "app", "entry": "main.te"}))
    (root / "main.te").write_text('''import { print } from "std/io";
import { V } from "./model";

fn main(): int {
    const a = new V { n: 3 };
    print(a.get());
    return 0;
}
''')
    model = root / "model.te"
    model.write_text('''export struct V { n: int; }
fn increment(step: int = 5): int => step;
export fn V.get(self: &Self): int => self.n + increment();
''')
    command = ("run", "--dev", "--split-ir", "2")
    assert run(compiler, root, *command).stdout.splitlines() == ["8"]
    replace(model, "self.n +", "self.n *")
    changed = run(compiler, root, *command)
    assert " · 1 definition" in changed.stderr and "› check types" not in changed.stderr, changed.stderr
    assert changed.stdout.splitlines() == ["15"]
    replace(model, "step: int = 5", "step: int = 6")
    changed = run(compiler, root, *command)
    assert " · 2 definitions" in changed.stderr and "› check types" not in changed.stderr, changed.stderr
    assert changed.stdout.splitlines() == ["18"]


def shared_default(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "many", "type": "app", "entry": "main.te"}))
    path = root / "main.te"
    path.write_text(
        'import { print } from "std/io";\nfn seed(n: int = 2): int => n;\n'
        + "".join(f"fn read{i}(): int => seed();\n" for i in range(40))
        + "fn main(): int {\n"
        + "".join(f"    print(read{i}());\n" for i in range(40))
        + "    return 0;\n}\n"
    )
    command = ("run", "--dev", "--split-ir", "2")
    assert run(compiler, root, *command).stdout.splitlines() == ["2"] * 40
    replace(path, "n: int = 2", "n: int = 7")
    changed = run(compiler, root, *command)
    assert " · 41 definitions" in changed.stderr and "› check types" not in changed.stderr, changed.stderr
    assert changed.stdout.splitlines() == ["7"] * 40
    replace(path, "read5(): int => seed()", "read5(): int => seed() + 1")
    changed = run(compiler, root, *command)
    assert " · 1 definition" in changed.stderr and "› check types" not in changed.stderr, changed.stderr
    assert changed.stdout.splitlines() == ["7"] * 5 + ["8"] + ["7"] * 34


def selection_aliases(compiler, root):
    (root / "project.json").write_text(json.dumps({"name": "aliases", "type": "app", "entry": "main.te"}))
    for folder, amount in (("first", 3), ("second", 7)):
        (root / folder / "nested").mkdir(parents=True)
        (root / folder / "value.te").write_text(f"export fn current(): int => {amount};\n")
    (root / "Value.te").write_text("export fn other(): int => 10;\n")
    link = root / "via"
    link.symlink_to("first/nested", target_is_directory=True)
    source = root / "main.te"
    code = '''import { print } from "std/io";
import { other } from "./Value";
import { current } from "./via/../value";

fn main(): int {
    print(other() + current());
    return 0;
}
'''
    source.write_text(code)
    command = ("run", "--dev", "--split-ir", "2")
    assert run(compiler, root, *command).stdout.splitlines() == ["13"]
    assert "ready from cache" in run(compiler, root, *command).stderr
    # The same raw spelling now leads to a different file. A fresh load
    # must not carry over an earlier pass's directory observations.
    link.unlink()
    link.symlink_to("second/nested", target_is_directory=True)
    updated = run(compiler, root, *command)
    assert updated.stdout.splitlines() == ["17"] and "ready from cache" not in updated.stderr, updated.stderr
    replace(root / "second/value.te", "=> 7;", "=> 9;")
    edited = run(compiler, root, *command)
    assert edited.stdout.splitlines() == ["19"] and "1 definition" in edited.stderr, edited.stderr

    # "./Value" cannot prove the spelling of a file reached through a
    # symlink followed by "..", even on a case-insensitive volume.
    previous = (root / "dist/main").read_bytes()
    source.write_text(code.replace("via/../value", "via/../Value"))
    wrong = run(compiler, root, *command, success=False)
    assert "error:" in wrong.stderr and (root / "dist/main").read_bytes() == previous
    source.write_text(code.replace("via/../value", "./" * 256 + "via/../value"))
    deep = run(compiler, root, *command, success=False)
    assert "component limit" in deep.stderr, deep.stderr
    source.write_text(code)
    assert run(compiler, root, *command).stdout.splitlines() == ["19"]


if __name__ == "__main__":
    if sys.platform not in ("linux", "darwin"):
        sys.exit("the development linker requires macOS or Linux")
    if len(sys.argv) != 2:
        sys.exit("usage: dev_declaration_incremental_gate.py /path/to/teyra")
    with TemporaryDirectory() as directory:
        first_tool_query(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        exercise(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        inferred_contracts(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        shared_default(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        concrete_method(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        borrowed_result(Path(sys.argv[1]).resolve(), Path(directory))
    with TemporaryDirectory() as directory:
        selection_aliases(Path(sys.argv[1]).resolve(), Path(directory))
    print("development declaration incremental gate passed")
