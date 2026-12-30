"""Exercise the terminal redraw and plain build-log paths."""

import argparse
import errno
import os
from pathlib import Path
import select
import subprocess
import sys
from tempfile import TemporaryDirectory
import time


CLEAR = b"\r\x1b[2K"


def terminal_build(command, root, environment):
    import pty

    master, slave = pty.openpty()
    result = bytearray()
    with subprocess.Popen(command, cwd=root, env=environment, stdin=subprocess.DEVNULL,
                          stdout=slave, stderr=slave) as process:
        os.close(slave)
        deadline = time.monotonic() + 120
        try:
            while time.monotonic() < deadline:
                if not select.select([master], [], [], 0.25)[0]:
                    continue
                try:
                    chunk = os.read(master, 65536)
                except OSError as error:
                    if error.errno != errno.EIO:
                        raise
                    break
                if not chunk:
                    break
                result.extend(chunk)
            else:
                raise AssertionError("terminal build timed out")
            return process.wait(timeout=3), bytes(result)
        finally:
            os.close(master)
            if process.poll() is None:
                process.kill()


def check(compiler, root):
    source = root / "main.te"
    source.write_text("fn main(): int => 0;\n", encoding="utf-8")
    command = [str(compiler), "build", "main.te", "--dev"]
    environment = {**os.environ, "CI": "", "TERM": "xterm-256color", "COLUMNS": "48", "NO_COLOR": "1"}
    environment.pop("TEYRA_BUILD_PROGRESS", None)

    status, terminal = terminal_build(command, root, environment)
    assert status == 0, terminal
    assert CLEAR in terminal and "✓ ready in".encode() in terminal, terminal
    assert b"objects" in terminal and b"\x1b[36" not in terminal, terminal

    captured = subprocess.run(command, cwd=root, env=environment, capture_output=True, timeout=120, check=True)
    assert CLEAR not in captured.stderr and b"ready from cache in" in captured.stderr, captured.stderr
    assert not captured.stdout, captured.stdout

    status, plain = terminal_build(command, root, {**environment, "TEYRA_BUILD_PROGRESS": "plain"})
    assert status == 0 and CLEAR not in plain and b"ready from cache in" in plain, plain

    source.write_text('fn main(): int => "invalid";\n', encoding="utf-8")
    status, failure = terminal_build(command, root, environment)
    assert status != 0 and CLEAR + b"error:" in failure, failure
    assert "✓ ready in".encode() not in failure, failure


def check_release_cache(compiler, root):
    root.mkdir()
    source = root / "main.te"
    source.write_text('import { print } from "std/io";\nfn main(): int { print("release"); return 0; }\n', encoding="utf-8")
    command = [str(compiler), "build", "main.te", "--prod"]
    environment = {**os.environ, "TEYRA_BUILD_PROGRESS": "plain", "NO_COLOR": "1"}

    status, cold = terminal_build(command, root, environment)
    assert status == 0 and b"check types" in cold, cold
    status, warm = terminal_build(command, root, environment)
    assert status == 0 and b"ready from cache" in warm and b"check types" not in warm, warm

    executed = subprocess.run([str(compiler), "run", "main.te", "--prod"], cwd=root, env=environment,
                              capture_output=True, timeout=120, check=True)
    assert executed.stdout.strip() == b"release" and b"cached " in executed.stderr, executed.stderr

    if sys.platform == "darwin":
        plist = root / "dist/main.dSYM/Contents/Info.plist"
        original = plist.read_bytes()
        plist.write_bytes(original + b"changed")
        status, repaired = terminal_build(command, root, environment)
        assert status == 0 and b"check types" in repaired, repaired
        assert plist.read_bytes() == original

    status, development = terminal_build([*command[:-1], "--dev"], root, environment)
    assert status == 0 and b"check types" in development, development
    status, release = terminal_build(command, root, environment)
    assert status == 0 and b"check types" in release, release

    source.write_text('fn main(): int => "invalid";\n', encoding="utf-8")
    status, error = terminal_build(command, root, environment)
    assert status != 0 and b"error:" in error, error


def check_debug_cache(compiler, root):
    """An exact debug hit must skip codegen and still validate all inputs."""
    root.mkdir()
    source = root / "main.te"
    dependency = root / "message.te"
    source.write_text('import { message } from "./message";\nimport { print } from "std/io";\n'
                      'fn main(): int { print(message()); return 0; }\n', encoding="utf-8")
    dependency.write_text('export fn message(): string => "first";\n', encoding="utf-8")
    env = {**os.environ, "TEYRA_BUILD_WORKER": "0", "NO_COLOR": "1"}

    def execute(*args, ok=True):
        process = subprocess.run([str(compiler), *args], cwd=root, env=env, capture_output=True, timeout=120)
        assert (process.returncode == 0) == ok, process.stderr
        return process

    execute("build", "main.te")
    receipt, = (root / ".teyra/build").glob("dev-*.receipt")
    original = receipt.read_bytes()
    before = receipt.stat().st_mtime_ns
    warm = execute("run", "main.te")
    assert warm.stdout.strip() == b"first" and b"cached " in warm.stderr, warm.stderr
    assert receipt.stat().st_mtime_ns == before
    # The in-memory build cache must not hide a damaged receipt or executable.
    receipt.write_bytes(original[:65])
    execute("build", "main.te")
    assert len(receipt.read_bytes()) > 65
    program = root / "dist/main"
    program.write_bytes(b"damaged")
    assert execute("run", "main.te").stdout.strip() == b"first"
    if sys.platform == "darwin":
        symbols = root / "dist/main.dSYM/Contents/Info.plist"
        metadata = symbols.read_bytes()
        symbols.write_bytes(metadata + b"changed")
        execute("build", "main.te")
        assert symbols.read_bytes() == metadata

    dependency.write_text('export fn message(): string => "second";\n', encoding="utf-8")
    assert execute("run", "main.te").stdout.strip() == b"second"
    assert b"cached " not in execute("build", "main.te", "--memory-check").stderr
    dependency.write_text('export fn message(): string => 0;\n', encoding="utf-8")
    assert b"error:" in execute("run", "main.te", ok=False).stderr


def check_sdk_overlap(compiler, root):
    """A physical SDK input can also be a relative import in a compiler build."""
    import json
    import shutil
    root.mkdir()
    std = Path(__file__).resolve().parents[2] / "std"
    local = root / "std"
    shutil.copytree(std, local, ignore=shutil.ignore_patterns(".teyra*", "dist"))
    source = root / "main.te"
    source.write_text('import { compareVersions } from "std/system/sdk/api_version";\n'
                      'import { compareVersions as direct } from "./std/system/sdk/api_version";\n'
                      'fn main(): int { const a = compareVersions("1", "2"); '
                      'const b = direct("1", "2"); return 0; }\n', encoding="utf-8")
    env = {**os.environ, "TEYRA_BUILD_WORKER": "0", "TEYRA_STD_SOURCE_DIR": str(local),
           "TEYRA_BUILD_PROGRESS": "plain", "NO_COLOR": "1"}
    env.pop("TEYRA_STD_BUNDLE", None)
    env.pop("TEYRA_STD_MANIFEST", None)
    def execute():
        p = subprocess.run([str(compiler), "build", "main.te"], cwd=root, env=env, capture_output=True, timeout=120)
        assert p.returncode == 0, p.stderr
        return p.stderr

    execute()
    receipts = list((root / ".teyra/build").glob("dev-*.receipt"))
    assert len(receipts) == 1, "the overlapping SDK input prevented caching"
    report = json.loads(receipts[0].read_text().split("\n", 5)[5])
    module = local / "system/sdk/api_version.te"
    found = [r for r in report["inputs"] if r["path"] == str(module.resolve())]
    assert len(found) == 1 and found[0]["standard_bundle"], found
    assert b"ready from cache" in execute()
    module.write_text(module.read_text() + "\n// new version\n", encoding="utf-8")
    assert b"check types" in execute()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    args = parser.parse_args()
    if os.name != "posix":
        print("build progress gate requires a POSIX terminal")
        return
    with TemporaryDirectory(prefix="teyra-progress-test-") as directory:
        root = Path(directory)
        check(args.compiler.resolve(), root)
        if sys.platform in ("darwin", "linux"):
            check_release_cache(args.compiler.resolve(), root / "release")
            check_debug_cache(args.compiler.resolve(), root / "debug")
            check_sdk_overlap(args.compiler.resolve(), root / "sdk")
    print("build progress gate passed")


if __name__ == "__main__":
    main()
