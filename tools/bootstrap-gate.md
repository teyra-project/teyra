# Optional selfhost bootstrap gate

`tools/bootstrap.ve` accepts `--gate <executable>`. When omitted, the
bootstrap keeps its existing order and performs generation 1, generation 2,
and exact LLVM comparison without an extra phase.

When supplied, the path must resolve to a regular file and is canonicalized
before the work directory is created. After the frozen source copy passes
preflight and SDK validation, and generation 1 has been built, the runner
starts the gate in the frozen source root with exactly four positional
arguments, in order:

1. Generation 1 executable path.
2. Frozen source root.
3. Canonical work root.
4. Canonical original project root.

The gate may read the frozen and original source roots and write temporary or
report files under the work root. It must not modify compiler, standard
library, tools, JSX, or native SDK source inputs in either source root. The
runner compares deterministic path/content manifests and the gate executable
SHA-256 before and after execution. A timeout, nonzero exit, changed input, or
changed gate executable fails the bootstrap and skips generation 2. Successful
gate details are recorded in both `gate-receipt.json` and the final
`receipt.json`.

After a successful gate, generation 2 is built from the same frozen source
root. The runner still emits LLVM from both generations and requires byte-for-
byte equality before writing the successful fixed-point receipt.

The gate is trusted local tooling, not a sandbox. The integrity checks detect
persistent source-file additions, removals, renames, and content changes; the
gate contract still forbids transient or metadata-only modifications.

The snapshot includes Veyra sources under the complete `native/` tree, so UI/backend gates receive the same immutable AppKit sources as compiler and SDK inputs. These backend files are covered by the before/after input manifest; platform execution is verified by the relevant native gate. Global `tests/` fixtures are separate inputs and must be copied to gate scratch with an explicit content hash.
