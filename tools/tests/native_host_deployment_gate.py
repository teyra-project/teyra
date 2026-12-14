#!/usr/bin/env python3
"""Check the public Lottie SDK against the pinned, offline ThorVG profile."""

from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[2]
ARCHIVE = ROOT / "native-gates/thorvg-cache/inputs/thorvg-v1.1.2-macos26-arm64.tar.gz"
DIGEST = "a5689852dfd57c8e0f93bf7662d5c9544d01d8027409700391d060ab993ec895"
PIN = "arm64-apple-macosx26.0.0"


def exercise(cli, directory, *, target=None, floor=None, archive=None, error=None):
    folder = Path(directory)
    files = ["media_lottie_test.te"]
    if not error:
        files = sorted(p.name for p in (ROOT / "std/media/tests").glob("media_lottie*_test.te"))
        assert len(files) >= 5
        shutil.copytree(ROOT / "fixtures", folder / "fixtures")
    for name in files:
        shutil.copy2(ROOT / "std/media/tests" / name, folder / name)

    cache = folder / ".teyra/build/native-dependencies"
    if archive is not None:
        sources = cache / "sources"
        sources.mkdir(parents=True)
        (sources / (DIGEST + ".tar.gz")).write_bytes(archive)
    env = {k: v for k, v in os.environ.items() if not k.startswith("DYLD_")}
    env.pop("MACOSX_DEPLOYMENT_TARGET", None)
    if floor:
        env["MACOSX_DEPLOYMENT_TARGET"] = floor
    report = folder / "result.json"
    args = [cli, "test", *files, "--memory-check", "--jobs", "1", "--report-json", report]
    if target:
        args.extend(["--target", target])
    result = subprocess.run(args, cwd=folder, env=env, text=True, timeout=360,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if error:
        assert result.returncode and error in result.stdout, result.stdout[-1500:]
        assert not list(cache.glob("*/receipt.json"))
        print("rejected", error, flush=True)
        return

    assert result.returncode == 0, result.stdout[-1500:]
    summary = json.loads(report.read_text())["summary"]
    assert summary["file_count"] == len(files) and summary["passed_test_count"] >= 32
    assert summary["failed_file_count"] == summary["no_tests_selected_file_count"] == 0
    receipts = list(cache.glob("*/receipt.json"))
    assert len(receipts) == 1
    receipt = json.loads(receipts[0].read_text())
    assert receipt["complete"] and receipt["archive_sha256"] == DIGEST
    assert receipt["target_triple"] == PIN and receipt["abi_family"] == "darwin-arm64"
    print(target or "host", summary["passed_test_count"], "Lottie tests passed", flush=True)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: native_host_deployment_gate.py /path/to/teyra")
    if (sys.platform != "darwin" or platform.machine() != "arm64"
            or int(platform.mac_ver()[0].split(".")[0]) < 26):
        sys.exit(0)
    compiler = Path(sys.argv[1]).resolve(strict=True)
    payload = ARCHIVE.read_bytes()
    assert sha256(payload).hexdigest() == DIGEST
    for case in [
        dict(archive=payload),
        dict(archive=payload, target=PIN),
        dict(archive=payload, floor="15.0", error="native dependency requires macOS"),
        dict(archive=payload, target="arm64-apple-macosx26.1.0",
             error="prebuilt archive target triple does not match"),
        dict(error="cache-only native package archive is missing"),
        dict(archive=payload + b"bad", error="cached native package archive SHA-256 mismatch"),
    ]:
        with TemporaryDirectory(prefix="teyra-host-deployment-") as work:
            exercise(compiler, work, **case)
