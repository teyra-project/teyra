#!/usr/bin/env python3
"""Separate CLI invocations must agree with a clean dev build."""

from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from tempfile import TemporaryDirectory


def exercise(compiler, root):
    (root / "project.json").write_text(json.dumps({
        "name": "build-worker-gate", "type": "app", "entry": "main.te"
    }))
    (root / "main.te").write_text(
        'import { print } from "std/io";\n'
        'import { amount } from "./logic";\n\n'
        'enum Phase { First, Second }\n'
        'fn rank(step: Phase): int {\n'
        '    const a = match step { Phase.First => 7, Phase.Second => 0 };\n'
        '    const b = match step { Phase.First => 0, Phase.Second => 1 };\n'
        '    return a + b;\n'
        '}\n'
        'fn main(): int { print(amount(rank(Phase.First))); return 0; }\n'
    )
    logic = root / "logic.te"
    base = "export fn amount(value: int): int => value * 3;\n"
    logic.write_text(base)
    exe = root / "dist" / "main"

    def build(*, valid=True, **overrides):
        env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain",
               "TEYRA_DEV_TRACE": "1", "TEYRA_BUILD_WORKER": "on", **overrides}
        proc = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                              text=True, capture_output=True, timeout=120)
        assert (proc.returncode == 0) == valid, proc.stdout + proc.stderr
        return proc.stderr

    def check_result(expected):
        result = subprocess.run([exe], cwd=root, text=True, capture_output=True,
                                timeout=20, check=True)
        assert result.stdout.strip() == str(expected), result

    assert "local build worker · request 1" in build()
    check_result(21)
    hit = build()
    assert "request 2" in hit and "ready from cache" in hit, hit

    # A same-size edit with the old mtime still has to be checked.
    before = logic.stat()
    logic.write_text(base.replace("* 3", "* 5"))
    os.utime(logic, ns=(before.st_atime_ns, before.st_mtime_ns))
    body = build()
    assert "reused project graph and types" in body and "reuse declarations" in body, body
    check_result(35)
    previous = sha256(exe.read_bytes()).digest()
    logic.write_text(base.replace("value: int", "value: string"))
    bad = build(valid=False)
    assert "logic.te:" in bad, bad
    assert sha256(exe.read_bytes()).digest() == previous
    check_result(35)

    # Revert to the last executable, then edit another file without changing
    # header positions. An enum with unit variants is still copyable after
    # the failed edit, even if no declaration needs to be lowered again.
    logic.write_text(base.replace("* 3", "* 5"))
    assert "ready from cache" in build()
    main = root / "main.te"
    original = main.read_text()
    main.write_text(original.replace("First => 7", "First => 8"))
    assert "reuse declarations" in build()
    check_result(40)
    main.write_text(original)
    assert "reuse declarations" in build()
    check_result(35)

    # Repair without reverting to a byte-identical source. Neither the failed
    # revision nor its type IDs may become the baseline for the next edit.
    revised = base.replace("value: int", "value: int, factor: int = 6").replace("* 3", "* factor")
    logic.write_text(revised)
    signature = build()
    assert "reused project graph and types" in signature, signature
    assert "reuse checked declaration kinds" in signature, signature
    assert "check affected declarations" in signature, signature
    check_result(42)

    # A live parsed receipt cannot mask a corrupt persisted archive.
    indexes = list((root / ".teyra" / "build").rglob("*.idx"))
    assert indexes
    for index in indexes:
        index.write_bytes(b"corrupt")
    logic.write_text(revised.replace("= 6", "= 7"))
    recovered = build()
    assert "› check types" in recovered, recovered
    check_result(49)

    # A replacement process must never inherit the preceding build's environment.
    switched = build(TEYRA_WORKER_GATE_VALUE="different")
    assert "local build worker · request 1" in switched, switched
    direct = build(TEYRA_BUILD_WORKER="off")
    assert "local build worker" not in direct, direct
    check_result(49)

    expiry = {"TEYRA_BUILD_WORKER_IDLE_MS": "1500"}
    assert "local build worker · request 1\n" in build(**expiry)
    assert "local build worker · request 2\n" in build(**expiry)
    time.sleep(2)
    assert "local build worker · request 1\n" in build(**expiry)

    # The path can be reused while the listener is blocked in poll. A check
    # only before poll would run a build from the renamed directory.
    old = root.with_name("previous")
    root.rename(old)
    root.mkdir()
    (root / "project.json").write_bytes((old / "project.json").read_bytes())
    main.write_text('import { print } from "std/io"; fn main(): int { print(64); return 0; }\n')
    assert "local build worker · request 1\n" in build(**expiry)
    check_result(64)


def jsx_and_borrows(compiler, root):
    (root / "project.json").write_text(json.dumps({
        "name": "revision-jsx", "type": "app", "entry": "main.te"
    }))
    main = root / "main.te"
    source = '''import { print } from "std/io";

fn Label(props: &{value: int}): int => props.value;
fn view(): int => <Label value={10} />;
fn pick(first: &string, second: &string): &string { return first; }

fn main(): int {
    const a = "a";
    const b = "b";
    print(view());
    print(pick(&a, &b));
    return 0;
}
'''
    env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain",
           "TEYRA_DEV_TRACE": "1", "TEYRA_BUILD_WORKER": "on"}

    def edit(text, expected, full=False, valid=True):
        main.write_text(text)
        proc = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                              text=True, capture_output=True, timeout=120)
        assert (proc.returncode == 0) == valid, proc.stderr
        if valid:
            assert ("› check types" in proc.stderr) == full, proc.stderr
            if not full:
                assert "reused project graph and types" in proc.stderr, proc.stderr
        result = subprocess.run([root / "dist" / "main"], cwd=root, text=True,
                                capture_output=True, timeout=20, check=True)
        assert result.stdout.splitlines() == expected, result
        return proc.stderr

    edit(source, ["10", "a"], full=True)
    source = source.replace("<Label value={10} />", "<Label\n    value={100 + 2}\n/>")
    shifted = edit(source, ["102", "a"])
    assert "reuse declarations" in shifted and "updated declaration spans" in shifted, shifted
    # The next edit targets a later function whose line and byte offset moved.
    invalid = source.replace("return 0;", 'return "bad";')
    line = invalid[:invalid.index('return "bad";')].count("\n") + 1
    diagnostic = edit(invalid, ["102", "a"], valid=False)
    assert f"main.te:{line}:" in diagnostic, diagnostic
    edit(source.replace("{100 + 2}", '{"broken"}'), ["102", "a"], valid=False)
    source = source.replace("<Label\n    value={100 + 2}\n/>", "<Label value={31} />")
    restored = edit(source, ["31", "a"])
    assert "reuse declarations" in restored and "updated declaration spans" in restored, restored
    source = source.replace("{ return first; }", "=> first;")
    edit(source, ["31", "a"])
    # The caller has a proof about the origin of the borrowed result.
    # Keeping the same signature isn't enough to reuse that proof.
    changed = edit(source.replace("=> first;", "=> second;"), ["31", "b"], full=True)
    assert "reference contract changed" in changed, changed


def repeated_paths(compiler, root):
    (root / "project.json").write_text(json.dumps({
        "name": "verified-paths", "type": "app", "entry": "main.te"
    }))
    via = root / "via"
    via.mkdir()
    other = root / "other"
    (other / "nested").mkdir(parents=True)
    (other / "values").mkdir()
    values = root / "values"
    values.mkdir()
    imports = ['import { print } from "std/io";']
    calls = []
    count = 20
    for i in range(count):
        (values / f"item{i}.te").write_text(f"export fn get{i}(): int => 1;\n")
        imports.append(f'import {{ get{i} }} from "./via/../values/item{i}";')
        calls.append(f"get{i}()")
    (root / "main.te").write_text("\n".join(imports) +
                                  "\nfn main(): int { print(" + " + ".join(calls) + "); return 0; }\n")
    exe = root / "dist/main"
    env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain",
           "TEYRA_DEV_TRACE": "1", "TEYRA_BUILD_WORKER": "on"}

    def check(expected, *, invalid=False, cached=False):
        before = sha256(exe.read_bytes()).digest() if invalid else None
        p = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                           text=True, capture_output=True, timeout=120)
        assert (p.returncode != 0) == invalid and "local build worker" in p.stderr, p.stderr
        assert ("ready from cache" in p.stderr) == cached, p.stderr
        if invalid:
            assert "error:" in p.stderr and sha256(exe.read_bytes()).digest() == before, p.stderr
        assert subprocess.check_output([exe], cwd=root, text=True, timeout=20).strip() == str(expected)

    check(count)
    check(count, cached=True)
    # This directory occurs only before "..". It still has to exist with
    # the exact spelling, including on a case-insensitive volume.
    via.rename(root / "Via")
    check(count, invalid=True)
    (root / "Via").rmdir()
    check(count, invalid=True)
    via.mkdir()
    check(count, cached=True)
    entry = values / "item0.te"
    entry.rename(values / "Item0.te")
    check(count, invalid=True)
    (values / "Item0.te").rename(entry)
    entry.write_text("export fn get0(): int => 2;\n")
    check(count + 1)
    # The same import now traverses a link. All old sources are untouched.
    for src in values.glob("*.te"):
        (other / "values" / src.name).write_text(src.read_text().replace("=> 1;", "=> 3;"))
    via.rmdir()
    via.symlink_to("other/nested", target_is_directory=True)
    check((count - 1) * 3 + 2)
    via.unlink()
    via.mkdir()
    check(count + 1)
    check(count + 1, cached=True)


if __name__ == "__main__":
    if sys.platform not in ("darwin", "linux") or len(sys.argv) != 2:
        sys.exit("usage on macOS or Linux: dev_build_worker_gate.py /path/to/teyra")
    with TemporaryDirectory(prefix="teyra-worker-gate-") as folder:
        project = Path(folder) / "active"
        project.mkdir()
        exercise(Path(sys.argv[1]).resolve(), project)
    with TemporaryDirectory(prefix="teyra-worker-jsx-") as folder:
        jsx_and_borrows(Path(sys.argv[1]).resolve(), Path(folder))
    with TemporaryDirectory(prefix="teyra-worker-paths-") as folder:
        repeated_paths(Path(sys.argv[1]).resolve(), Path(folder))
    print("development build worker gate passed")
