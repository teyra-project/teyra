#!/usr/bin/env python3
"""Exercise focused development builds through the public CLI."""

from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def run(compiler, root, *args, success=True):
    proc = subprocess.run(
        [str(compiler), *args],
        cwd=root,
        text=True,
        capture_output=True,
        env={**os.environ, "NO_COLOR": "1", "TEYRA_BUILD_PROGRESS": "plain"},
        timeout=120,
    )
    if (proc.returncode == 0) != success:
        raise AssertionError(proc.stdout + proc.stderr)
    return proc


def assert_incremental(proc, output):
    assert proc.stdout.splitlines() == output, proc.stdout + proc.stderr
    assert "check edited function" in proc.stderr, proc.stderr
    assert "1 object to compile" in proc.stderr, proc.stderr
    assert "rebuilt " in proc.stderr, proc.stderr
    assert "› check types" not in proc.stderr, proc.stderr
    assert "› partition LLVM" not in proc.stderr, proc.stderr


def exercise(compiler, root):
    (root / "project.json").write_text(
        json.dumps({"name": "function-gate", "type": "app", "entry": "main.te"})
    )
    (root / "main.te").write_text(
        'import { print } from "std/io";\n'
        'import { amount, label } from "./logic";\n\n'
        'fn main(): int {\n'
        '    print(amount(3));\n'
        '    print(label(3));\n'
        '    return 0;\n'
        '}\n'
    )
    logic = root / "logic.te"
    baseline = (
        'export native fn fixtureNative(): int => 17;\n\n'
        'fn scale(value: int): int => value * 2;\n\n'
        'fn scaleNew(value: int): int => value * 5;\n\n'
        'export fn amount(value: int): int => scale(value) + 1;\n\n'
        'export fn label(value: int): string => value > 0 ? "yes" : "no";\n'
    )
    logic.write_text(baseline)
    cmd = ("run", "--dev", "--split-ir", "2")
    first = run(compiler, root, *cmd)
    assert first.stdout.splitlines() == ["7", "yes"], first.stdout
    assert "ready from cache" in run(compiler, root, *cmd).stderr

    # Rebuilding a missing executable must validate cached object contents,
    # including changes that leave the recorded size unchanged.
    objects = root / ".teyra" / "build" / "objects"
    cached = sorted(objects.glob("*.o"))
    assert len(cached) > 1
    damaged = cached[0]
    original = damaged.read_bytes()
    tag, key, size, digest, usage_size, usage_digest = damaged.with_suffix(".meta").read_text().split()
    usage = damaged.with_suffix(".su").read_bytes()
    assert (int(usage_size), usage_digest) == (len(usage), sha256(usage).hexdigest())
    assert (tag, key, int(size), digest) == ("teyra-object-v2", damaged.stem, len(original), sha256(original).hexdigest())
    damaged.write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
    # Pruning a full cache must keep the objects already chosen for this link.
    stale = []
    for number in range(520):
        path = objects / f"{number:032x}.o"
        assert not path.exists()
        path.write_bytes(b"unused")
        path.with_suffix(".meta").write_text("unused")
        stale.append(path)
    (root / "dist" / "main").unlink()
    repaired = run(compiler, root, *cmd)
    assert repaired.stdout.splitlines() == ["7", "yes"], repaired.stdout
    assert f"LLVM 1 to compile, {len(cached) - 1} reused" in repaired.stderr, repaired.stderr
    assert damaged.read_bytes() == original
    assert all(path.is_file() for path in cached)
    assert sum(path.exists() for path in stale) < 512
    assert all(path.exists() == path.with_suffix(".meta").exists() for path in stale)

    # The report is part of the object receipt. An intact object alone cannot
    # authorize reuse if the reported frame sizes have changed.
    report = next(p.with_suffix(".su") for p in cached if p.with_suffix(".su").stat().st_size)
    original_report = report.read_bytes()
    report.write_bytes(bytes([original_report[0] ^ 1]) + original_report[1:])
    (root / "dist" / "main").unlink()
    remeasured = run(compiler, root, *cmd)
    assert remeasured.stdout.splitlines() == ["7", "yes"], remeasured.stdout
    assert f"LLVM 1 to compile, {len(cached) - 1} reused" in remeasured.stderr, remeasured.stderr
    assert report.read_bytes() == original_report

    saved, = (root / ".teyra" / "build").glob("functions-*/plan.json")
    old_plan = json.loads(saved.read_text())
    assert "fixtureNative" in old_plan["exports"]
    old_objects = old_plan["objects"]

    # Change the AST and length of a function with a checked direct callee.
    updated = baseline.replace(
        '=> scale(value) + 1;',
        '{\n    if value > 0 {\n        return scale(value) + 4;\n    }\n    return 0;\n}',
    )
    logic.write_text(updated)
    assert_incremental(run(compiler, root, *cmd), ["10", "yes"])
    new_plan = json.loads(saved.read_text())
    assert new_plan["exports"] == old_plan["exports"]
    new_objects = new_plan["objects"]
    assert len(new_objects) == len(old_objects)
    assert sum(old != new for old, new in zip(old_objects, new_objects)) == 1
    nm_flags = ["-gU"] if sys.platform == "darwin" else ["-D"]
    symbols = subprocess.check_output(["nm", *nm_flags, root / "dist" / "main"], text=True)
    assert any(line.split()[-1].lstrip("_") == "fixtureNative" for line in symbols.splitlines() if line)

    # The prior edit moved this function's byte offsets. Its string literals
    # are lowered into the new LLVM object and stay independent of old data.
    updated = updated.replace('"yes"', '"changed"')
    logic.write_text(updated)
    assert_incremental(run(compiler, root, *cmd), ["10", "changed"])

    logic.write_text(updated.replace("return 0;", 'return "invalid";'))
    invalid = run(compiler, root, *cmd, success=False)
    assert "return value has an incompatible type" in invalid.stderr, invalid.stderr
    assert "logic.te:" in invalid.stderr and "› check types" not in invalid.stderr, invalid.stderr
    retained = subprocess.check_output([root / "dist" / "main"], text=True)
    assert retained.splitlines() == ["10", "changed"], retained

    # A callee that was unreachable at the baseline requires a full build.
    updated = updated.replace("scale(value) + 4", "scaleNew(value) + 4")
    logic.write_text(updated)
    new_call = run(compiler, root, *cmd)
    assert new_call.stdout.splitlines() == ["19", "changed"], new_call.stdout
    assert "› check types" in new_call.stderr and "rebuilt " not in new_call.stderr

    # A changed signature can introduce new caller diagnostics.
    logic.write_text(updated.replace("fn amount(value: int): int", "fn amount(value: int): string"))
    signature = run(compiler, root, *cmd, success=False)
    assert "› check types" not in signature.stderr and "error:" in signature.stderr, signature.stderr
    assert "check affected declarations" in signature.stderr and "logic.te:" in signature.stderr, signature.stderr

    # Missing/corrupt previous objects cannot authorize a focused link.
    logic.write_text(updated)
    assert "ready from cache" in run(compiler, root, *cmd).stderr
    plan = json.loads(saved.read_text())
    (saved.parent / f'{plan["objects"][-1]}.o').write_bytes(b"damaged")
    logic.write_text(updated.replace('"changed"', '"safe"'))
    recovery = run(compiler, root, *cmd)
    assert recovery.stdout.splitlines() == ["19", "safe"], recovery.stdout
    assert "› check types" in recovery.stderr and "rebuilt " not in recovery.stderr


if __name__ == "__main__":
    if sys.platform not in ("darwin", "linux"):
        sys.exit("focused development relinking requires macOS or Linux")
    if len(sys.argv) != 2:
        sys.exit("usage: dev_function_incremental_gate.py /path/to/teyra")
    with TemporaryDirectory(prefix="teyra-function-gate-") as directory:
        exercise(Path(sys.argv[1]).resolve(), Path(directory))
    print("development function incremental gate passed")
