# Reproducible Veyra benchmark

This directory contains a small Python-standard-library-only benchmark for two Veyra executables. It copies each pinned fixture into a new isolated project directory for every invocation, then runs serial paired commands. Cases cover small array/control-flow code, fixed-array inference, nested/chained generics, an async program, and an invalid const kind. The valid small case is run as well as checked; larger examples are checked or emitted as IR to keep the first comparison bounded.

The manifest pins the fixture SHA-256 values and records their validated corpus origin. The runner checks exit codes, diagnostics, expected run output and nonempty IR; it writes full stdout/stderr plus hashes, argv, cwd, compiler and input identities, elapsed time and timeout state to the output receipt. A timeout or identity mismatch is a failed result, never omitted. Runs are serial, have no warmup, and use fresh working directories so existing caches do not make repetitions asymmetric.

Example, to run only when the machine is available:

```sh
python3 -B tools/perf_benchmark/benchmark.py \
  --rust /absolute/path/to/rust-bootstrap/veyra \
  --veyra /absolute/path/to/self-hosted/veyra \
  --output /absolute/path/to/new/benchmark-output \
  --repeats 3 --timeout 900
```

The output path must be new or empty. Each compiler command has its own project folder and logs. This measures compiler CLI wall time; it is a small reproducible diagnostic set, not a full correctness suite or a claim of performance parity.
