#!/usr/bin/env python3
"""Measure compiler command latency without keeping logs or build artifacts.

The probe runs check, emit-ir, a cold release build, and a cached release build
for one or two compilers.  It copies the input into a fresh temporary project
for every repetition, uses the host `time -l` counters when available, and
prints one JSON document to stdout.  Temporary projects are removed on exit.

This is a measurement tool only.  It does not compare correctness, change the
compiler, or write receipts.  Build both compilers with the same source tree
and the same flags before comparing them; numbers from different trees include
the embedded standard-library payload as part of the measured work.

Example:

  python3 -B tools/compiler_perf_probe.py \
      --compiler-a bin/teyra \
      --compiler-b build/teyra-self \
      --input tools/perf_benchmark/fixtures/control_arrays/main.te \
      --repeats 3
"""

from __future__ import annotations

import argparse
import hashlib
import json
import resource
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SCHEMA = "teyra-compiler-perf-v1"
COMMANDS = ("check", "emit-ir", "build-cold", "build-cached")


def _median(values):
    return int(statistics.median(values)) if values else None


def _stats(samples):
    if not samples:
        return {"samples": [], "min": None, "median": None,
                "max": None, "mean": None, "stdev": None, "cv": None}
    ordered = sorted(samples)
    mean = statistics.fmean(samples)
    stdev = statistics.pstdev(samples) if len(samples) > 1 else 0.0
    return {
        "samples": samples,
        "min": ordered[0],
        "median": _median(samples),
        "max": ordered[-1],
        "mean": int(mean),
        "stdev": int(stdev),
        "cv": (stdev / mean) if mean else None,
    }


def _parse_time_l(stderr: str):
    result = {}
    lines = stderr.splitlines()
    for line in lines:
        parts = line.split()
        if len(parts) >= 2 and parts[1] in ("real", "user", "sys"):
            try:
                result[parts[1] + "_s"] = float(parts[0])
            except ValueError:
                pass
        elif "maximum resident set size" in line:
            try:
                result["max_rss_bytes"] = int(parts[0])
            except (ValueError, IndexError):
                pass
        elif "instructions retired" in line:
            try:
                result["instructions"] = int(parts[0])
            except (ValueError, IndexError):
                pass
        elif "cycles elapsed" in line:
            try:
                result["cycles"] = int(parts[0])
            except (ValueError, IndexError):
                pass
    return result


def _run(command, cwd, timeout):
    started = time.monotonic_ns()
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    completed = subprocess.run(
        command, cwd=cwd, stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE, timeout=timeout,
    )
    wall = time.monotonic_ns() - started
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    metrics = {
        "wall_ns": wall,
        "user_ns": int((after.ru_utime - before.ru_utime) * 1_000_000_000),
        "sys_ns": int((after.ru_stime - before.ru_stime) * 1_000_000_000),
    }
    if completed.returncode != 0:
        message = completed.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError("command failed (%d): %s" % (completed.returncode, message[:500]))
    return metrics


def _run_timed(time_bin, command, cwd, timeout):
    """Run with time -l when present; fall back to child usage accounting."""
    if time_bin is None:
        return _run(command, cwd, timeout)
    started = time.monotonic_ns()
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    completed = subprocess.run(
        [time_bin, "-l"] + command, cwd=cwd, stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE, timeout=timeout,
    )
    elapsed = time.monotonic_ns() - started
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    if completed.returncode != 0:
        message = completed.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError("command failed (%d): %s" % (completed.returncode, message[:500]))
    metrics = _parse_time_l(completed.stderr.decode("utf-8", "replace"))
    # monotonic and getrusage give finer resolution than time's two decimals;
    # keep the time -l counters for peak RSS, instructions and cycles.
    metrics["wall_ns"] = elapsed
    metrics["user_ns"] = int((after.ru_utime - before.ru_utime) * 1_000_000_000)
    metrics["sys_ns"] = int((after.ru_stime - before.ru_stime) * 1_000_000_000)
    if "real_s" in metrics:
        metrics["time_real_ns"] = int(metrics["real_s"] * 1_000_000_000)
    return metrics


def _copy_input(source: Path, directory: Path) -> Path:
    target = directory / "main.te"
    shutil.copyfile(source, target)
    return target


def _compiler_identity(path: Path):
    digest = hashlib.sha256()
    try:
        with path.open("rb") as stream:
            for block in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(block)
        size = path.stat().st_size
    except OSError:
        return {"size": None, "sha256": None}
    return {"size": size, "sha256": digest.hexdigest()}


def _run_iteration(compiler: Path, source: Path, time_bin, timeout):
    """Run all four commands once in a fresh project directory."""
    with tempfile.TemporaryDirectory(prefix="teyra-perf-") as raw:
        directory = Path(raw)
        entry = _copy_input(source, directory)
        ir = directory / "program.ll"
        program = directory / "program"
        return {
            "check": _run_timed(
                time_bin, [str(compiler), "check", str(entry)], directory, timeout),
            "emit-ir": _run_timed(
                time_bin, [str(compiler), "emit-ir", str(entry), "-o", str(ir)], directory, timeout),
            # A fresh output is a cache miss; the second identical command is
            # expected to reuse the native artifact from the project cache.
            "build-cold": _run_timed(
                time_bin, [str(compiler), "build", "--release", str(entry), "-o", str(program)], directory, timeout),
            "build-cached": _run_timed(
                time_bin, [str(compiler), "build", "--release", str(entry), "-o", str(program)], directory, timeout),
        }


def _run_series(compilers, source, time_bin, timeout, repeats):
    """Interleave compilers so host drift does not favor one side."""
    results = {label: {name: [] for name in COMMANDS} for label, _ in compilers}
    errors = {label: [] for label, _ in compilers}
    for repeat in range(repeats):
        order = compilers if repeat % 2 == 0 else list(reversed(compilers))
        for label, path in order:
            try:
                metrics = _run_iteration(path, source, time_bin, timeout)
            except (RuntimeError, subprocess.TimeoutExpired) as error:
                errors[label].append(str(error))
                continue
            for name in COMMANDS:
                results[label][name].append(metrics[name])
    return results, errors


def _metric_summary(runs):
    return {
        "wall_ns": _stats([run["wall_ns"] for run in runs]),
        "user_ns": _stats([run["user_ns"] for run in runs]),
        "sys_ns": _stats([run["sys_ns"] for run in runs]),
        "max_rss_bytes": _stats([run["max_rss_bytes"] for run in runs if "max_rss_bytes" in run]),
        "instructions": _stats([run["instructions"] for run in runs if "instructions" in run]),
        "cycles": _stats([run["cycles"] for run in runs if "cycles" in run]),
        "time_real_ns": _stats([run["time_real_ns"] for run in runs if "time_real_ns" in run]),
        "max_rss_peak_bytes": max((run.get("max_rss_bytes", 0) for run in runs), default=0),
    }


def _phase_values(results):
    keys = ("check", "emit-ir", "build-cold", "build-cached")
    count = min(len(results[key]) for key in keys)
    phases = {
        "frontend_check_ns": [],
        "llvm_emit_ns": [],
        "clang_and_link_ns": [],
        "cache_hit_saved_ns": [],
    }
    for index in range(count):
        check = results["check"][index]["wall_ns"]
        emit = results["emit-ir"][index]["wall_ns"]
        cold = results["build-cold"][index]["wall_ns"]
        cached = results["build-cached"][index]["wall_ns"]
        phases["frontend_check_ns"].append(check)
        phases["llvm_emit_ns"].append(emit - check)
        phases["clang_and_link_ns"].append(cold - emit)
        phases["cache_hit_saved_ns"].append(cold - cached)
    return {name: _stats(values) for name, values in phases.items()}


def _compiler_block(label, path, results, errors):
    summary = {name: _metric_summary(runs) for name, runs in results.items()}
    return {
        "label": label,
        "identity": _compiler_identity(path),
        "commands": summary,
        "phases": _phase_values(results),
        "errors": errors,
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler-a", required=True, type=Path)
    parser.add_argument("--compiler-b", type=Path)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--repeats", type=int, default=2,
                        help="fresh-project measurements per command (default: 2)")
    parser.add_argument("--timeout", type=float, default=900.0,
                        help="seconds per compiler invocation (default: 900)")
    parser.add_argument("--label-a", default="a")
    parser.add_argument("--label-b", default="b")
    args = parser.parse_args(argv)

    if args.repeats < 1:
        parser.error("--repeats must be positive")
    if not args.compiler_a.is_file():
        parser.error("compiler-a is not a file: %s" % args.compiler_a)
    if args.compiler_b is not None and not args.compiler_b.is_file():
        parser.error("compiler-b is not a file: %s" % args.compiler_b)
    if not args.input.is_file():
        parser.error("input is not a file: %s" % args.input)

    # time -l is the macOS report format.  Other hosts use monotonic wall time
    # plus getrusage, which the harness already collects for every command.
    time_bin = "/usr/bin/time" if (sys.platform == "darwin" and
                                   Path("/usr/bin/time").is_file()) else None

    compilers = [(args.label_a, args.compiler_a.resolve())]
    if args.compiler_b is not None:
        compilers.append((args.label_b, args.compiler_b.resolve()))

    document = {
        "schema": SCHEMA,
        "repeats": args.repeats,
        "commands": list(COMMANDS),
        "input": args.input.name,
        "timer": "time -l" if time_bin else "monotonic + getrusage",
        "compilers": [],
    }
    results, errors = _run_series(compilers, args.input.resolve(), time_bin,
                                  args.timeout, args.repeats)
    for label, path in compilers:
        document["compilers"].append(
            _compiler_block(label, path, results[label], errors[label]))

    json.dump(document, sys.stdout, indent=2, sort_keys=True)
    sys.stdout.write("\n")
    return 0 if all(not entry["errors"] for entry in document["compilers"]) else 1


if __name__ == "__main__":
    raise SystemExit(main())
