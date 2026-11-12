#!/usr/bin/env python3
"""Small, reproducible paired benchmark for Rust-bootstrap and Veyra binaries.

Uses only Python's standard library. It runs commands serially, writes each
compiler invocation into a fresh project directory, and records raw output,
hashes, exit codes, timeouts and wall time in receipt.json.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import time
from datetime import datetime, timezone

HERE = Path(__file__).resolve().parent
MANIFEST = HERE / "cases.json"
SAFE_UNSET = ("VEYRA_CLANG", "VEYRA_JSX_MACRO")


def sha_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def load_cases() -> dict:
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    if data.get("schema") != "veyra-perf-v1" or not isinstance(data.get("cases"), list):
        raise ValueError("unsupported fixture manifest")
    names: set[str] = set()
    for case in data["cases"]:
        name = case.get("name")
        if not isinstance(name, str) or not name or name in names:
            raise ValueError(f"invalid or duplicate case name: {name!r}")
        names.add(name)
        fixture = (HERE / case["source"]).resolve()
        fixture.relative_to(HERE)
        if not fixture.is_file() or sha_file(fixture) != case.get("source_sha256"):
            raise ValueError(f"missing or changed fixture: {case['source']}")
        if case.get("expect") not in ("run", "reject"):
            raise ValueError(f"invalid expectation for {name}")
        if not case.get("commands") or any(mode not in ("check", "emit-ir", "run") for mode in case["commands"]):
            raise ValueError(f"invalid command list for {name}")
        if case["expect"] == "reject" and case["commands"] != ["check"]:
            raise ValueError(f"negative case must only run check: {name}")
        if case["expect"] == "run" and not isinstance(case.get("stdout"), str):
            raise ValueError(f"positive case lacks expected stdout: {name}")
    return data


def check_result(case: dict, mode: str, code: int, stdout: str, stderr: str, timed_out: bool) -> tuple[bool, str]:
    if timed_out:
        return False, "timeout"
    if case["expect"] == "reject":
        passed = mode == "check" and code == 1 and stderr.lstrip().startswith("error:")
        return passed, "expected compiler rejection" if passed else "expected exit 1 and error diagnostic"
    if code != 0:
        return False, f"expected exit 0, got {code}"
    if "error:" in stdout.lower() or "error:" in stderr.lower():
        return False, "unexpected error diagnostic"
    if mode == "run":
        passed = stdout.replace("\r\n", "\n") == case["stdout"]
        return passed, "stdout matched" if passed else "stdout mismatch"
    if mode == "emit-ir" and not stdout.strip():
        return False, "emit-ir produced no output"
    return True, "exit and diagnostic assertion passed"


def execute(binary: Path, key: str, case: dict, mode: str, repeat: int,
            output: Path, timeout: int, env: dict[str, str]) -> dict:
    fixture = (HERE / case["source"]).resolve()
    trial = output / "runs" / key / case["name"] / mode / f"repeat-{repeat:02d}"
    project = trial / "project"
    project.mkdir(parents=True, exist_ok=False)
    source = project / "main.ve"
    shutil.copyfile(fixture, source)
    source_before = sha_file(source)
    stdout_path, stderr_path = trial / "stdout.log", trial / "stderr.log"
    command = [str(binary), mode, str(source)]
    start = time.perf_counter()
    timed_out, code = False, None
    with stdout_path.open("xb") as stdout_stream, stderr_path.open("xb") as stderr_stream:
        try:
            result = subprocess.run(command, cwd=project, env=env, stdin=subprocess.DEVNULL,
                                    stdout=stdout_stream, stderr=stderr_stream,
                                    timeout=timeout, check=False)
            code = result.returncode
        except subprocess.TimeoutExpired:
            timed_out, code = True, 124
            stderr_stream.write(f"BENCHMARK TIMEOUT after {timeout}s\n".encode())
    elapsed = time.perf_counter() - start
    out = stdout_path.read_text(encoding="utf-8", errors="replace")
    err = stderr_path.read_text(encoding="utf-8", errors="replace")
    passed, assertion = check_result(case, mode, code, out, err, timed_out)
    source_after = sha_file(source)
    if source_before != case["source_sha256"] or source_after != source_before:
        passed, assertion = False, "materialized input changed or identity mismatch"
    return {
        "compiler": key, "compiler_path": str(binary), "compiler_sha256": sha_file(binary),
        "case": case["name"], "complexity": case.get("complexity"), "mode": mode, "repeat": repeat,
        "command": command, "cwd": str(project), "timeout_seconds": timeout,
        "timed_out": timed_out, "exit_code": code, "elapsed_seconds": round(elapsed, 6),
        "fixture_path": str(fixture), "fixture_sha256": case["source_sha256"],
        "materialized_source_sha256_before": source_before, "materialized_source_sha256_after": source_after,
        "stdout": out, "stdout_sha256": sha_file(stdout_path), "stdout_path": str(stdout_path),
        "stderr": err, "stderr_sha256": sha_file(stderr_path), "stderr_path": str(stderr_path),
        "assertion": assertion, "passed": passed,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rust", required=True, type=Path, help="Rust-bootstrap Veyra executable")
    parser.add_argument("--veyra", required=True, type=Path, help="self-hosted Veyra executable")
    parser.add_argument("--output", required=True, type=Path, help="new or empty output directory")
    parser.add_argument("--repeats", type=int, default=1, help="serial measured repetitions, default 1")
    parser.add_argument("--timeout", type=int, default=900, help="timeout per invocation in seconds")
    args = parser.parse_args()
    if args.repeats < 1 or args.timeout < 1:
        parser.error("--repeats and --timeout must be positive")
    rust, veyra, output = (path.resolve() for path in (args.rust, args.veyra, args.output))
    for label, binary in (("Rust bootstrap", rust), ("Veyra", veyra)):
        if not binary.is_file():
            parser.error(f"{label} binary does not exist: {binary}")
    if rust == veyra:
        parser.error("--rust and --veyra must identify different binaries")
    if output.exists() and any(output.iterdir()):
        parser.error(f"output directory must be new or empty: {output}")
    output.mkdir(parents=True, exist_ok=True)
    config = load_cases()
    env = os.environ.copy()
    for key in SAFE_UNSET:
        env.pop(key, None)
    fixture_hashes = {case["name"]: sha_file((HERE / case["source"]).resolve()) for case in config["cases"]}
    binaries_before = {"rust": sha_file(rust), "veyra": sha_file(veyra)}
    receipt_path = output / "receipt.json"
    receipt = {
        "schema": "veyra-repro-benchmark-v1", "status": "running",
        "started_utc": datetime.now(timezone.utc).isoformat(),
        "script_sha256": sha_file(Path(__file__).resolve()), "manifest_sha256": sha_file(MANIFEST),
        "source_corpus": config.get("source_corpus"),
        "source_corpus_sha256": config.get("source_corpus_sha256"),
        "host": {"system": platform.system(), "release": platform.release(), "machine": platform.machine(),
                 "python": platform.python_version()},
        "rust_binary": str(rust), "veyra_binary": str(veyra), "binaries_before": binaries_before,
        "fixture_hashes_before": fixture_hashes, "repeats": args.repeats, "timeout_seconds": args.timeout,
        "execution": "serial paired; fresh working directory per invocation; alternating compiler order; no warmup",
        "environment_unset": list(SAFE_UNSET), "results": [],
    }
    receipt_path.write_text(json.dumps(receipt, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    compiler_order = [("veyra", veyra), ("rust", rust)]
    for case_index, case in enumerate(config["cases"]):
        for mode in case["commands"]:
            for repeat in range(1, args.repeats + 1):
                order = compiler_order if (case_index + repeat) % 2 else list(reversed(compiler_order))
                for key, binary in order:
                    row = execute(binary, key, case, mode, repeat, output, args.timeout, env)
                    receipt["results"].append(row)
                    receipt_path.write_text(json.dumps(receipt, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
                    state = "TIMEOUT" if row["timed_out"] else ("PASS" if row["passed"] else "FAIL")
                    print(f"{key} {case['name']} {mode} #{repeat}: {row['elapsed_seconds']:.3f}s exit={row['exit_code']} {state}", flush=True)
    fixture_hashes_after = {case["name"]: sha_file((HERE / case["source"]).resolve()) for case in config["cases"]}
    binaries_after = {"rust": sha_file(rust), "veyra": sha_file(veyra)}
    all_passed = len(receipt["results"]) == sum(len(case["commands"]) for case in config["cases"]) * args.repeats * 2
    all_passed = all_passed and all(row["passed"] for row in receipt["results"])
    receipt.update({"finished_utc": datetime.now(timezone.utc).isoformat(),
                    "fixture_hashes_after": fixture_hashes_after, "binaries_after": binaries_after,
                    "inputs_unchanged": fixture_hashes == fixture_hashes_after,
                    "binaries_unchanged": binaries_before == binaries_after})
    receipt["status"] = "passed" if all_passed and receipt["inputs_unchanged"] and receipt["binaries_unchanged"] else "failed"
    # Per-case medians keep the raw rows authoritative while making quick review easier.
    groups: dict[str, list[float]] = {}
    for row in receipt["results"]:
        groups.setdefault(f"{row['compiler']}:{row['case']}:{row['mode']}", []).append(row["elapsed_seconds"])
    receipt["median_seconds"] = {key: statistics.median(values) for key, values in groups.items()}
    receipt_path.write_text(json.dumps(receipt, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"final {receipt['status']}: {receipt_path}", flush=True)
    return 0 if receipt["status"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
