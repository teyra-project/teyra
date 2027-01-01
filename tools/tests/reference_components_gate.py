"""Build a standalone recursive-reference checker and verify its real process paths."""
from pathlib import Path
import argparse
import json
import os
import re
import subprocess
import tempfile


def run_suite(exe, root, env):
    tests = {}
    fallback = ("errors", "fail", "truncated", "both", "work", "order", "damaged")
    for mode in ("normal", "path", "serial", "cancel", "interruptible", *fallback):
        case = root / mode
        case.mkdir()
        unrelated = case / "unrelated"
        unrelated.write_text("keep")
        packet_root = case / "packets"
        packet_root.mkdir()
        receipt = case / "receipt"
        runtime = dict(env, TEYRA_TEST_COMPONENT=mode, TEYRA_TEST_RECEIPT=str(receipt),
                       TEYRA_REFERENCE_JOBS="1" if mode == "serial" else "4",
                       TMPDIR=str(packet_root), TMP=str(packet_root), TEMP=str(packet_root))
        result = subprocess.run([exe], cwd=case, env=runtime, capture_output=True, text=True, timeout=90)
        assert result.returncode == 0, (mode, result.stdout, result.stderr)
        assert "reference component solver ok" in result.stdout, (mode, result.stdout)
        ran = re.search(r"references: 2 recursive bodies checked by worker, (\d+) input bytes, (\d+) output bytes",
                        result.stderr)
        retry = "references: retrying components serially" in result.stderr
        assert bool(ran) == (mode == "normal"), (mode, result.stderr)
        assert retry == (mode in fallback), (mode, result.stderr)
        if mode in ("normal", "fail", "truncated", "errors", "serial", "interruptible"):
            skipped = mode in ("errors", "interruptible")
            reused = re.findall(r"references: (\d+) identical lea(?:f|ves) reused", result.stderr)
            assert reused == ([] if skipped else ["1"]), (mode, result.stderr)
            callers = re.findall(r"references: (\d+) equivalent callers? reused", result.stderr)
            assert callers == ([] if skipped else ["2"]), (mode, result.stderr)
            workers = {"normal": 2, "errors": 2, "interruptible": 3}.get(mode, 0)
            assert f"{workers} leaves checked by workers" in result.stderr, (mode, result.stderr)
        assert receipt.exists() == (mode != "cancel" and mode not in fallback), mode
        assert not list(packet_root.glob("teyra-reference-*")), mode
        assert unrelated.read_text() == "keep"
        row = dict(path="parallel" if ran else "fallback" if retry else "serial", published=receipt.exists())
        if ran:
            row.update(input_bytes=int(ran[1]), output_bytes=int(ran[2]))
        tests[mode] = row
        print(mode, row, flush=True)
    return tests


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if args.out and args.out.exists():
        parser.error("choose an unused result path")
    compiler = args.compiler.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="teyra-components.") as temp:
        root = Path(temp)
        exe = root / ("check.exe" if os.name == "nt" else "check")
        env = {k: v for k, v in os.environ.items() if not k.startswith("TEYRA_")}
        env.update(TEYRA_BUILD_WORKER="0", TEYRA_SDK_CACHE="off", TEYRA_CACHE="0",
                   TEYRA_REFERENCE_JOBS="1", TMPDIR=temp, TMP=temp, TEMP=temp)
        subprocess.run([compiler, "build", "compiler/tests/reference_components_selftest.te",
                        "--memory-check", "-o", exe], cwd=args.root, env=env, timeout=240, check=True)
        tests = run_suite(exe, root, env)
        if args.out:
            with args.out.open("x") as file:
                json.dump(dict(memory_check=True, tests=tests), file, indent=2)


if __name__ == "__main__":
    main()
