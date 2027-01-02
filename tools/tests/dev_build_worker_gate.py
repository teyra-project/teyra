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


def append_functions(compiler, root):
    """A new private helper must not renumber the other linked modules."""
    (root / "project.json").write_text(json.dumps({
        "name": "worker-private-helpers", "type": "app", "entry": "main.te"
    }))
    (root / "main.te").write_text(
        'import { print } from "std/io";\n'
        'import { add } from "./left";\n'
        'import { sum } from "./right";\n'
        'fn main(): int { print(sum()); return 0; }\n'
    )
    left = root / "left.te"
    right = root / "right.te"
    left.write_text('export fn add(n: int): int => n + 1;\n')
    right.write_text(
        'import { add } from "./left";\n'
        'fn twice<T>(x: T): T => x;\n'
        'export fn sum(): int => twice<int>(add(7)) + 2;\n'
    )
    env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain",
           "TEYRA_DEV_TRACE": "1", "TEYRA_BUILD_WORKER": "on", "TEYRA_BUILD_WORKER_IDLE_MS": "5000"}
    exe = root / "dist/main"

    def build(expected, mode="edit", worker="on", diagnostic="left.te:"):
        old = sha256(exe.read_bytes()).digest() if exe.exists() else None
        result = subprocess.run([compiler, "build", "--dev"], cwd=root,
                                env={**env, "TEYRA_BUILD_WORKER": worker},
                                text=True, capture_output=True, timeout=120)
        log = result.stderr
        if mode == "bad":
            assert result.returncode and diagnostic in log, log
            assert sha256(exe.read_bytes()).digest() == old
        else:
            assert result.returncode == 0, log
            if mode == "edit":
                assert "compile and relink affected code" in log and "› check types" not in log, log
            elif mode == "full":
                assert "› check types" in log, log
            else:
                assert mode == "hit" and "ready from cache" in log, log
        assert subprocess.check_output([exe], cwd=root, text=True, timeout=20).strip() == str(expected)

    build(10, "full")
    left.write_text('export fn add(n: int): int => n + step();\n\nfn step(): int => 4;\n')
    build(13)
    build(13, "hit")
    left.write_text(left.read_text().replace('=> 4;', '=> 5;'))
    build(14)
    # Force the next call through the persisted wire index, not resident state.
    right.write_text(right.read_text().replace(' + 2;', ' + 3;'))
    build(15, worker="off")
    left.write_text(left.read_text().replace('=> 5;', '=> 6;'))
    build(16)
    valid = left.read_text()
    left.write_text(valid + 'fn extra(): int => "not an int";\n')
    build(16, "bad")
    left.write_text(valid.replace('=> 6;', '=> extra();') + 'fn extra(): int => 7;\n')
    build(17)
    # Restore a previous permutation from disk. Add two more private
    # functions in a different module, then edit the generic caller.
    right.write_text(right.read_text().replace(' + 3;', ' + totalBonus();')
                     + 'fn totalBonus(): int => addBonus(1);\n'
                     + 'fn addBonus(n: int): int => n + 3;\n')
    build(18, worker="off")
    right.write_text(right.read_text().replace('add(7)', 'add(9)'))
    build(20)
    # Adding a body on its own must not require touching its future caller.
    valid = left.read_text() + 'fn standalone(): int => 9;\n'
    left.write_text(valid)
    build(20)
    left.write_text(valid.replace('=> extra();', '=> standalone();'))
    build(22, worker="off")
    valid = left.read_text()
    left.write_text(valid + 'fn standalone(): int => 4;\n')
    build(22, "bad")
    left.write_text(valid + 'fn brokenBorrow(): &string { const text = "local"; return &text; }\n')
    build(22, "bad")
    left.write_text(valid)
    build(22, "hit")
    # A new public name or a method can change lookup in unedited code.
    left.write_text(left.read_text() + 'export fn publicHelper(): int => 0;\n')
    build(22, "full")

    # The entry wrapper is not a regular dependent. Rechecking only the
    # added helper must not allow main's inferred ABI to change.
    entry = root / "main.te"
    original = entry.read_text().replace("main(): int", "main()")
    entry.write_text(original)
    build(22, "full")
    entry.write_text(original.replace("return 0;", "return newResult();")
                     + "fn newResult(): bool => true;\n")
    build(22, "bad", worker="off", diagnostic="main must return int or void")
    entry.write_text(original.replace("return 0;", "return false;"))
    build(22, "bad", diagnostic="main must return int or void")
    entry.write_text(original)
    build(22, "hit")

    # The previously verified result of relay must not hide an inference
    # cycle closed by the newly declared helper. Do not run a recursive
    # candidate. build() checks the failed status and prior digest first.
    for i, relay in enumerate(("fn relay(n: auto) => base(n);", "fn relay(n: int): auto => base(n);")):
        src = ('import { print } from "std/io";\n'
               'fn base(n: int) => n;\n' + relay +
               '\nfn main(): int { print(relay(4)); return 0; }\n')
        entry.write_text(src)
        build(4, "edit" if i else "full")
        entry.write_text(src.replace("=> n;", "=> pathNext(n);")
                         + "fn pathNext(n: int) => relay(n);\n")
        build(4, "bad", diagnostic="recursive function needs an explicit return type")

    # An unused declaration may have been checked but omitted from the
    # original link. It needs a stack slot as soon as it becomes reachable.
    entry.write_text('import { print } from "std/io";\n'
                     'fn dormant(): int => 1;\n'
                     'fn main(): int { print(5); return 0; }\n')
    build(5, "full")
    entry.write_text(entry.read_text().replace("=> 1;", "=> 6;").replace("print(5)", "print(fresh())")
                     + "fn fresh(): int => dormant();\n")
    build(6)
    entry.write_text(entry.read_text().replace("=> 6;", "=> 7;"))
    build(7, worker="off")
    entry.write_text(entry.read_text().replace("=> dormant();", "=> dormant() + 1;"))
    build(8)

    # Insert between existing functions, then before the first function.
    # Check edits to both the relocated declaration and the new caller.
    entry.write_text(entry.read_text().replace('fn main()', 'fn middle(): int => 2;\n\nfn main()')
                     .replace('dormant() + 1', 'dormant() + middle()'))
    build(9)
    entry.write_text(entry.read_text().replace('fn dormant()', 'fn front(): int => 10;\n\nfn dormant()')
                     .replace('=> 7;', '=> front();'))
    build(12, worker="off")
    entry.write_text(entry.read_text().replace('=> 2;', '=> 4;'))
    build(14)
    entry.write_text(entry.read_text().replace('=> 10;', '=> 11;'))
    build(15)
    # Moving a default changes its synthetic symbol. Such an edit requires
    # a new checked index and must not reuse the older initializer.
    entry.write_text(entry.read_text().replace("fn middle(): int => 4;", "fn middle(x: int = 4): int => x;"))
    build(15)
    entry.write_text(entry.read_text().replace("fn middle(", "fn bonus(): int => 2;\nfn middle(")
                     .replace("=> x;", "=> x + bonus();"))
    build(17, "full")


def import_names(compiler, root):
    """Check individual and grouped edits to named imports, including following edges."""
    (root / "project.json").write_text('{"name":"worker-imports","type":"app","entry":"main.te"}\n')
    (root / "main.te").write_text(
        'import { print } from "std/io";\n'
        'import { points } from "./award";\n'
        'import { price } from "./logic";\n'
        'import { tax, rebate, tip } from "./numbers";\n'
        'import { gift } from "./other";\n'
        'fn main(): int { if points() + rebate() + tip() + gift() != 29 { return 1; } print(price() + tax()); return 0; }\n')
    (root / "award.te").write_text('export fn points(): int => 7;\nfn secret(): int => 5;\n')
    (root / "numbers.te").write_text('export fn base(): int => 5;\nexport fn tax(): int => 2;\n'
                                     'export fn rebate(): int => 4;\nexport fn tip(): int => 10;\n'
                                     'fn hidden(): int => 99;\n')
    (root / "other.te").write_text('export fn fee(): int => 1;\nexport fn base(): int => 33;\n'
                                   'export fn gift(): int => 8;\n')
    logic = root / "logic.te"
    plain = ('import { base } from "./numbers";\n'
             'import { fee } from "./other";\n'
             'export fn price(): int => base() + fee();\n')
    named = plain.replace("{ base }", "{ base, tax }").replace(" + fee()", " + fee() + tax()")
    binary = root / "dist/main"

    def check(source, expected, mode="edit", worker="on"):
        installed = sha256(binary.read_bytes()).digest() if binary.exists() else None
        logic.write_text(source)
        env = {**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain",
               "TEYRA_DEV_TRACE": "1", "TEYRA_BUILD_WORKER": worker, "TEYRA_BUILD_WORKER_IDLE_MS": "3000"}
        result = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                                capture_output=True, text=True, timeout=90)
        log = result.stderr
        if mode == "bad":
            assert result.returncode and "error:" in log.lower(), log
            assert sha256(binary.read_bytes()).digest() == installed
        else:
            assert not result.returncode, log
            if mode == "edit":
                assert "compile and relink affected code" in log and "› check types" not in log, log
            else:
                assert mode == "full" and "› check types" in log, log
        assert subprocess.check_output([binary], cwd=root, text=True, timeout=20).strip() == str(expected)

    check(plain, 8, "full")
    statement = 'import { points } from "./award";\n'
    with_points = plain.replace('+ fee();', '+ fee() + points();')
    check(statement + with_points, 15)
    check(statement.replace("points", "secret") + with_points, 15, "bad")
    check(plain, 8, worker="off")
    check(with_points.replace("export fn", statement + "export fn"), 15, worker="off")
    check(plain, 8)
    # Shifting an authored nominal type is outside the relocation proof.
    record = plain.replace('export fn price', 'struct Discount { value: int; }\nexport fn price')
    check(record, 8, "full")
    check(statement + record.replace("+ fee();", "+ fee() + points();"), 15, "full")
    check(plain, 8, "full")
    # A new edge to an unloaded file must use the normal full compiler.
    (root / "more.te").write_text('export fn points(): int => 30;\n')
    check(statement.replace("award", "more") + with_points, 38, "full")
    check(plain, 8, "full")
    group = named.replace("base, tax", "base, tax, rebate").replace("{ fee }", "{ gift, fee }")
    group = group.replace("+ tax();", "+ tax() + rebate() + gift();")
    check(group, 22)
    check(group.replace("rebate", "hidden"), 22, "bad")
    check(group.replace("tax, rebate", "tax, tax"), 22, "bad")
    check(group.replace("tax", "tip"), 30, worker="off")
    check(plain, 8)
    # A new comment between changed lists must never be skipped as if it
    # were part of a proved binding edit.
    check(group.replace(';\nimport { gift', '; /* extra */\nimport { gift'), 22, "full")
    check(plain, 8, "full")
    check(named, 10)
    check(named.replace("tax()", "tax() * 3"), 14)
    check(named.replace("tax", "hidden"), 14, "bad")
    check(named.replace("base, tax", "base"), 14, "bad")
    check(named.replace("base, tax", "base, tax as fee"), 14, "bad")
    check(plain, 8, worker="off")
    check(named, 10, worker="off")
    check(plain, 8)
    spaced = plain.replace("export fn", "/* outer /* inner */ note */\r\nexport fn")
    check(spaced, 8)
    check(spaced + "// no trailing newline", 8, worker="off")
    check(spaced + "/* broken", 8, "bad")
    check(spaced.replace("export fn", "fn"), 8, "bad")
    check(spaced.replace("export fn", "// export fn"), 8, "bad")
    check(plain, 8)
    check(plain.replace("./numbers", "./other"), 36, "full")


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

    def edit(text, expected, full=False, valid=True, inserted=False):
        main.write_text(text)
        proc = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                              text=True, capture_output=True, timeout=120)
        assert (proc.returncode == 0) == valid, proc.stderr
        if valid:
            assert ("› check types" in proc.stderr) == full, proc.stderr
            if inserted:
                assert "compile and relink affected code" in proc.stderr, proc.stderr
            elif not full:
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
    origin = source.replace("=> first;", "=> second;")
    extracted = origin.replace('fn view(): int => <Label value={31} />;',
                               'fn Caption(): int => <Label value={41} />;\nfn view(): int => <Caption />;')
    assert origin != extracted
    edit(extracted.replace('value={41}', 'value={missingValue}'), ["31", "b"], valid=False)
    edit(extracted, ["41", "b"], inserted=True)
    edit(extracted.replace('value={41}', 'value={51}'), ["51", "b"])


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
    with TemporaryDirectory(prefix="teyra-worker-append-") as folder:
        append_functions(Path(sys.argv[1]).resolve(), Path(folder))
    with TemporaryDirectory(prefix="teyra-worker-import-") as folder:
        import_names(Path(sys.argv[1]).resolve(), Path(folder))
    with TemporaryDirectory(prefix="teyra-worker-jsx-") as folder:
        jsx_and_borrows(Path(sys.argv[1]).resolve(), Path(folder))
    with TemporaryDirectory(prefix="teyra-worker-paths-") as folder:
        repeated_paths(Path(sys.argv[1]).resolve(), Path(folder))
    print("development build worker gate passed")
