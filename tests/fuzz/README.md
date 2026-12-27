# Compiler fuzz corpus

This directory holds the bounded input corpus and the notes for
`tools/compiler_fuzz.te`. The harness treats the selected compiler's `check` as a black box:
it spawns the compiler for each unmutated seed and each mutation, with a
per-case timeout, and classifies the result.

## Corpus

`corpus/manifest.json` lists every seed with an id, a relative `.te` path and an
oracle (`accept` or `reject`). All files are small, self-contained programs with
no imports so a campaign does not depend on the standard library build cache.

- `valid_*.te` must be accepted by `check` (`exit 0`).
- `invalid_*.te` must be rejected with an `error:` diagnostic (`exit 1`).

The manifest path is relative to this directory. Paths may not contain `/` or
`\`; ids must be unique. Add a seed only when its oracle has been checked
against the seed compiler.

## Mutation strategy

The harness uses SplitMix64 with the `--seed` value. Corpus cases are loaded in
manifest order, so the same seed, iteration count, corpus and compiler produce
the same case order and the same operation log. Each iteration:

1. Selects one seed from the corpus.
2. Applies 1 to 3 mutations. Each mutation is bounded to a small byte span and
   the case is capped at 4096 bytes.
3. Writes the resulting bytes to a fresh directory and runs
   `bin/teyra check case.te` there with `--timeout-ms`.

Mutation families, selected by a fixed integer roll from the same generator:

- **byte**: delete 1-8 bytes, insert 1-8 printable ASCII bytes, or replace 1-6
  bytes. These operate on the UTF-8 byte sequence, so they can also produce
  malformed UTF-8.
- **trivia**: insert whitespace, a line comment or a block comment at a token
  boundary (or at offset zero when the input has no tokens).
- **token**: scan identifiers, numbers, strings, comments and punctuation, then
  delete a token, duplicate a token, or replace it with one item from a small
  fixed token vocabulary. String and comment delimiters are respected by the
  scanner.
- **truncate**: keep a random prefix. A one-byte input loses its only byte; a
  longer input keeps at least one byte.

The token vocabulary deliberately includes incomplete delimiters, invalid
escapes, a BOM, and non-ASCII identifiers. The goal is bounded parser and
checker coverage, not grammar generation.

## Classification

Every run is classified as one of:

- `accepted`: exit status 0.
- `diagnostic`: exit status 1 and a line starting with `error:` on stderr.
- `hang`: the process exceeded `--timeout-ms` and was killed.
- `crash`: any other exit status, including signals (128 + signal number).
- `abnormal`: exit status 1 without an `error:` diagnostic.

Diagnostics are deduplicated by a normalized signature: the absolute case path
and the `line:column` prefix are removed, then the first `error:` line is used.
Crash and hang signatures include the exit status or timeout reason and the
first normalized stderr line.

Ordinary parse and type errors are expected and never fail a campaign. The
exit status is non-zero only when:

- a seed marked `reject` is accepted, or a seed marked `accept` is rejected
  (the corpus oracle is wrong or the compiler regressed in a way the oracle
  can see);
- any case hangs, crashes or exits 1 without a diagnostic.

A mutation of an invalid seed may become acceptable; that is reported as an
acceptance but is not a failure, because the mutation oracle is unknown.

## Running

```sh
./build/teyra run tools/compiler_fuzz.te -- --compiler "$PWD/build/teyra" --iterations 100 --seed 1
./build/teyra run tools/compiler_fuzz.te -- --compiler "$PWD/build/teyra" --iterations 100 --seed 1 --json
./build/teyra run tools/compiler_fuzz.te -- --compiler "$PWD/build/teyra" --iterations 200 --seed 7 \
  --timeout-ms 15000 --keep-failures
./build/teyra run tools/compiler_fuzz.te -- --iterations 100 --seed 1 \
  --timeout-ms 30000 --compiler "$PWD/build/teyra"
```

A compiler built from source is considerably slower than the pinned seed.
Use at least `--timeout-ms 30000` for a source build to avoid classifying normal
checks as hangs.

Options:

- `--iterations N` (default 100, must be positive)
- `--seed N` (default 1, decimal u64)
- `--timeout-ms N` (default 10000)
- `--root PATH` (default `.`; compiler defaults to `PATH/bin/teyra`, corpus is
  `PATH/tests/fuzz/corpus`)
- `--compiler PATH` (optional; use a compiler built from current source instead
  of `PATH/bin/teyra`)
- `--json` (one deterministic JSON object on stdout)
- `--keep-failures` (keep only failure artifacts under the work directory;
  the directory is printed when a failure is kept)
- `--work PATH` (optional and must be new or empty; otherwise a directory
  under the system temporary directory named `teyra-compiler-fuzz-<seed>` is
  used)
- `--help`

Failure artifacts are never committed. By default the work directory is
removed after the campaign. With `--keep-failures`, only
`failures/*.te`, `failures/*.stderr.txt` and `failures/*.json` are retained;
the directory is printed at the end.

A hang is timing-dependent. The rest of the output and the case/operation log
are deterministic for a given seed and corpus. Use the same timeout when
comparing receipts.
