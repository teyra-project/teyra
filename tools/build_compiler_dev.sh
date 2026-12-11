#!/bin/sh
# Build the compiler with the optimized development profile: O2 native code,
# no debug metadata, split LLVM units and the content-addressed object cache.
# Release artifacts keep their separate --release path.
#
# Compiler logic does not include the generated embedded standard data; in a
# repository tree the runtime standard bundle supplies std. A build receipt
# therefore lets an unchanged compiler source tree reuse the existing binary
# even after a std-only edit. Pass --force to rebuild regardless.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
force=0
print_digest=0
out=""
while [ "$#" -gt 0 ]; do
    case $1 in
        --force) force=1; shift ;;
        --print-digest) print_digest=1; shift ;;
        -h|--help) echo "usage: $0 [--force | --print-digest] [OUTPUT]" >&2; exit 0 ;;
        *) out=$1; shift ;;
    esac
done
out=${out:-"$root/build/teyra-dev"}
compiler=${TEYRA:-"$root/bin/teyra"}
receipt="$out.source-digest"

source_digest() {
    python3 - "$root" <<'PY'
import hashlib
import os
import sys

root = sys.argv[1]
skip = {
    os.path.join("compiler", "standard", "sources.te"),
    os.path.join("compiler", "standard", "catalog_data.te"),
}
files = []
for base in ("compiler", "extensions/jsx"):
    start = os.path.join(root, base)
    for directory, subdirectories, names in os.walk(start):
        if os.path.relpath(directory, root).split(os.sep)[:2] == ["compiler", "tests"]:
            subdirectories[:] = []
            continue
        for name in names:
            if not name.endswith(".te"):
                continue
            path = os.path.join(directory, name)
            relative = os.path.relpath(path, root)
            if relative in skip:
                continue
            files.append(relative)
exports = os.path.join("tools", "standard_exports.json")
if os.path.exists(os.path.join(root, exports)):
    files.append(exports)
files.sort()
digest = hashlib.sha256()
digest.update(b"compiler-dev-v2\n")
for relative in files:
    digest.update(relative.encode("utf-8"))
    digest.update(b"\0")
    with open(os.path.join(root, relative), "rb") as handle:
        while True:
            block = handle.read(1 << 20)
            if not block:
                break
            digest.update(block)
    digest.update(b"\0")
print(digest.hexdigest())
PY
}

refresh_bundle() {
    if [ ! -x "$out" ]; then return 0; fi
    generator="$root/tools/dist/generate_std_bundle"
    stale=0
    [ -x "$generator" ] || stale=1
    for source in "$root/tools/generate_std_bundle.te" "$root/tools/generate_sources.te" "$root/tools/generate_catalog.te" "$root/compiler/standard/source_names.te" "$root/compiler/standard/source_lookup.te"; do
        [ -f "$source" ] || continue
        [ "$source" -nt "$generator" ] && stale=1
    done
    if [ "$stale" -eq 1 ]; then
        mkdir -p "$root/tools/dist"
        if ! "$out" build "$root/tools/generate_std_bundle.te" -o "$generator" >/dev/null 2>&1; then
            echo "compiler-dev: warning: could not build the standard bundle generator" >&2
            return 0
        fi
    fi
    if ! "$generator" --project "$root" >/dev/null 2>&1; then
        echo "compiler-dev: warning: could not refresh the standard bundle manifest" >&2
    fi
}

current=$(source_digest)
if [ "$print_digest" -eq 1 ]; then
    printf '%s\n' "$current"
    exit 0
fi
if [ "$force" -eq 0 ] && [ -x "$out" ] && [ -f "$receipt" ] && [ "$(cat "$receipt")" = "$current" ]; then
    manifest="$root/std/.teyra-standard-bundle.json"
    if [ ! -f "$manifest" ] || [ -n "$(find "$root/std" -name '*.te' -newer "$manifest" -print -quit 2>/dev/null)" ] || [ "$root/tools/standard_exports.json" -nt "$manifest" ]; then
        echo "compiler-dev: standard bundle manifest is stale; run tools/generate_std_bundle.te" >&2
    fi
    echo "compiler-dev: compiler sources unchanged; reused $out"
    exit 0
fi

# Serialize heavyweight compiler builds across parallel agents and worktrees:
# at most three clang/LLVM images at a time. Coding and tests still run
# concurrently.
slots="${TEYRA_COMPILER_BUILD_SLOTS:-$HOME/.cache/teyra/compiler-dev-slots}"
mkdir -p "$slots"
slot=""
while [ -z "$slot" ]; do
    for candidate in 1 2 3; do
        if mkdir "$slots/$candidate" 2>/dev/null; then
            slot="$slots/$candidate"
            break
        fi
    done
    if [ -z "$slot" ]; then sleep 5; fi
done
trap 'rmdir "$slot" 2>/dev/null' EXIT INT TERM
"$compiler" build "$root/compiler/main.te" --dev -o "$out"
printf '%s\n' "$current" > "$receipt"
refresh_bundle
echo "compiler-dev: built $out"
