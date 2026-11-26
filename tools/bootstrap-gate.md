# Optional selfhost bootstrap gate

`tools/bootstrap.te` accepts `--gate <executable>` and optional
`--gate-generation 1|2`. The generation option requires `--gate` and defaults
to `1`. When the gate is omitted, the
bootstrap keeps its existing order and performs generation 1, generation 2,
and exact LLVM comparison without an extra phase.

When supplied, the path must resolve to a regular file and is canonicalized
before the work directory is created. The gate runs after the selected
generation is built: generation 1 by default, or generation 2 with
`--gate-generation 2`. Both compiler generations are always built. A
generation-2 gate therefore runs after the O3 second build and before either
LLVM emission; a successful gate still must pass the same fixed-point and
input-integrity checks before the final receipt is accepted. The runner starts
the gate in the frozen source root with exactly four positional arguments, in
order:

1. Selected generation executable path.
2. Frozen source root.
3. Canonical work root.
4. Canonical original project root.

The gate may read the frozen and original source roots and write temporary or
report files under the work root. It must not modify compiler, standard
library, tools, JSX, or native SDK source inputs in either source root. The
runner compares deterministic path/content manifests and hashes both the gate
executable and selected compiler before and after execution. A timeout,
nonzero exit, changed input, or changed executable fails the bootstrap and
prevents an acceptance receipt. Successful gate details, including selected
generation and compiler hash, are recorded in both `gate-receipt.json` and the
final `receipt.json`.

With the default generation-1 gate, generation 2 is built only after the gate
passes. With a generation-2 gate, both builds precede the gate. In either
mode, the runner emits LLVM from both generations and requires byte-for-byte
equality before writing the successful fixed-point receipt.

The gate is trusted local tooling, not a sandbox. The integrity checks detect
persistent source-file additions, removals, renames, and content changes; the
gate contract still forbids transient or metadata-only modifications.

The snapshot includes Teyra sources under the complete `native/` tree, so UI/backend gates receive the same immutable AppKit sources as compiler and SDK inputs. These backend files are covered by the before/after input manifest; platform execution is verified by the relevant native gate. Global `tests/` fixtures are separate inputs and must be copied to gate scratch with an explicit content hash.
