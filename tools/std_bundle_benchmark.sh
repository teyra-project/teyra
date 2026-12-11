#!/bin/sh
# Acceptance benchmark for the runtime standard-library bundle.
#
# A std-only change (a new std module registered in the standard manifest) is
# turned into data: the probe source is added, the bundle manifest is
# regenerated, and the compiler is rebuilt through tools/build_compiler_dev.sh.
# The compiler logic tree is unchanged, so the rebuild must reuse the existing
# image (zero compiler work). A check that imports the new module proves the
# running compiler actually reads the external catalog.
#
# The benchmark is self-restoring: it backs up and restores
# tools/standard_exports.json and std/.teyra-standard-bundle.json, and removes
# the untracked probe source on every exit path.
set -u
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
compiler=${TEYRA_DEV:-"$root/build/teyra-dev"}
bootstrap=${TEYRA:-}
work=""
budget_check=0
keep=0
negative=1
while [ "$#" -gt 0 ]; do
    case $1 in
        --compiler) compiler=$2; shift 2 ;;
        --bootstrap) bootstrap=$2; shift 2 ;;
        --work) work=$2; keep=1; shift 2 ;;
        --check) budget_check=1; shift ;;
        --keep-work) keep=1; shift ;;
        --no-negative) negative=0; shift ;;
        -h|--help)
            echo "usage: $0 [--compiler PATH] [--bootstrap PATH] [--work DIR] [--check] [--keep-work] [--no-negative]" >&2
            exit 0 ;;
        *) echo "std-bundle-benchmark: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ ! -x "$compiler" ]; then
    echo "std-bundle-benchmark: compiler is not executable: $compiler" >&2
    exit 2
fi
if [ -z "$bootstrap" ]; then bootstrap="$root/bin/teyra"; fi
if [ ! -x "$bootstrap" ]; then
    echo "std-bundle-benchmark: bootstrap compiler is not executable: $bootstrap" >&2
    exit 2
fi

cleanup_work=0
if [ -z "$work" ]; then
    work=$(mktemp -d "${TMPDIR:-/tmp}/teyra-std-bundle-bench.XXXXXX") || exit 2
    cleanup_work=1
fi
mkdir -p "$work/probe" || exit 2

manifest="$root/std/.teyra-standard-bundle.json"
probe_package="$root/std/benchmark_probe"
probe_source="$probe_package/index.te"
probe_entry="$work/probe/main.te"
exports_manifest="$root/tools/standard_exports.json"
manifest_backup="$work/manifest.backup"
exports_backup="$work/standard_exports.backup"
lock="$root/.teyra-std-bundle-bench.lock"
had_manifest=0
if [ -f "$manifest" ]; then
    cp "$manifest" "$manifest_backup" || exit 2
    had_manifest=1
fi
cp "$exports_manifest" "$exports_backup" || exit 2
if ! mkdir "$lock" 2>/dev/null; then
    echo "std-bundle-benchmark: another benchmark holds $lock" >&2
    exit 2
fi
if ! mkdir "$probe_package"; then
    rmdir "$lock"
    exit 2
fi
restore() {
    rm -f "$probe_source"
    rmdir "$probe_package" 2>/dev/null || true
    cp "$exports_backup" "$exports_manifest"
    if [ "$had_manifest" -eq 1 ]; then
        cp "$manifest_backup" "$manifest"
    else
        rm -f "$manifest"
    fi
    rmdir "$lock" 2>/dev/null || true
    if [ "$keep" -eq 0 ] && [ "$cleanup_work" -eq 1 ]; then rm -rf "$work"; fi
}
trap restore EXIT INT TERM

cat > "$probe_source" <<'TEYRA'
export fn benchmarkProbe(): int => 1017;
TEYRA
cat > "$probe_entry" <<'TEYRA'
import { benchmarkProbe } from "std/benchmark_probe";

fn main(): int {
    if benchmarkProbe() != 1017 { return 1; }
    return 0;
}
TEYRA
python3 - "$exports_manifest" <<'PY'
import json
import sys

path = sys.argv[1]
with open(path, encoding="utf-8") as handle:
    rows = json.load(handle)
if any(row.get("path") == "std/benchmark_probe" for row in rows):
    raise SystemExit("benchmark probe is already registered")
rows.append({"path": "std/benchmark_probe", "exports": ["benchmarkProbe"]})
with open(path, "w", encoding="utf-8") as handle:
    json.dump(rows, handle, ensure_ascii=False, indent=2)
    handle.write("\n")
PY

measure() {
    name=$1
    shift
    /usr/bin/time -l "$@" >"$work/$name.out" 2>"$work/$name.time"
    status=$?
    real=$(awk '/ real /{print $1}' "$work/$name.time")
    user=$(awk '/ user /{print $1}' "$work/$name.time")
    sys=$(awk '/ sys /{print $1}' "$work/$name.time")
    rss=$(awk '/maximum resident set size/{print $1}' "$work/$name.time")
    printf '%s %s %s %s' "${real:-0}" "${user:-0}" "${sys:-0}" "${rss:-0}"
    return "$status"
}

hash_file() {
    shasum -a 256 "$1" | awk '{print $1}'
}

generator="$root/tools/dist/generate_std_bundle"
if [ ! -x "$generator" ] || [ "$root/compiler/standard/source_names.te" -nt "$generator" ]; then
    mkdir -p "$root/tools/dist"
    if ! "$bootstrap" build "$root/tools/generate_std_bundle.te" -o "$generator" >"$work/generator_build.out" 2>&1; then
        echo "std-bundle-benchmark: cannot build the bundle generator" >&2
        sed -n '1,40p' "$work/generator_build.out" >&2
        exit 1
    fi
fi
binary_before=$(hash_file "$compiler")
generation=$(measure bundle_generate env -u TEYRA_STD_BUNDLE "$generator" --project "$root")
generation_status=$?
if [ "$generation_status" -ne 0 ]; then
    echo "std-bundle-benchmark: bundle generation failed" >&2
    sed -n '1,40p' "$work/bundle_generate.out" >&2
    exit 1
fi

# A std-only change must not rebuild the compiler. The wrapper compares the
# compiler logic sources only; embedded generated data and std are data.
rebuild=$(TEYRA="$bootstrap" measure rebuild "$root/tools/build_compiler_dev.sh" "$compiler")
rebuild_status=$?
binary_after=$(hash_file "$compiler")

probe=$(measure probe_check env -u TEYRA_STD_BUNDLE -u TEYRA_STD_MANIFEST -u TEYRA_STD_SOURCE_DIR "$compiler" check "$probe_entry")
probe_status=$?
explicit=$(measure probe_check_explicit env -u TEYRA_STD_MANIFEST -u TEYRA_STD_SOURCE_DIR TEYRA_STD_BUNDLE="$root/std" "$compiler" check "$probe_entry")
explicit_status=$?

negative_status=0
negative_detail="skipped"
if [ "$negative" -eq 1 ]; then
    cp "$manifest" "$work/manifest.good"
    python3 - "$manifest" <<'PY'
import json
import sys

path = sys.argv[1]
with open(path, encoding="utf-8") as handle:
    document = json.load(handle)
document["profile"] = "release"
with open(path, "w", encoding="utf-8") as handle:
    json.dump(document, handle, ensure_ascii=False)
PY
    negative_result=$(measure negative env -u TEYRA_STD_MANIFEST -u TEYRA_STD_SOURCE_DIR TEYRA_STD_BUNDLE="$root/std" "$compiler" check "$probe_entry")
    negative_status=$?
    if [ "$negative_status" -eq 0 ]; then
        negative_detail="FAIL: wrong profile was accepted"
    else
        negative_detail="pass: wrong profile rejected"
    fi
    cp "$work/manifest.good" "$manifest"
fi

bundle_bytes=0
if [ -f "$manifest" ]; then bundle_bytes=$(wc -c < "$manifest" | tr -d ' '); fi
modules=$(python3 - "$manifest" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    print(len(json.load(handle)["modules"]))
PY
)

printf 'std-bundle-benchmark compiler_sha256=%s compiler_unchanged=%s modules=%s bundle_bytes=%s\n' \
    "$binary_before" "$([ "$binary_before" = "$binary_after" ] && echo yes || echo no)" "$modules" "$bundle_bytes"
printf 'std-bundle-benchmark bundle_generate wall=%s user=%s sys=%s rss=%s\n' $generation
printf 'std-bundle-benchmark rebuild wall=%s user=%s sys=%s rss=%s status=%s mode=%s\n' $rebuild "$rebuild_status" "$(grep -q "compiler sources unchanged" "$work/rebuild.out" && echo reused || echo built)"
printf 'std-bundle-benchmark check wall=%s user=%s sys=%s rss=%s status=%s\n' $probe "$probe_status"
printf 'std-bundle-benchmark check_explicit wall=%s user=%s sys=%s rss=%s status=%s\n' $explicit "$explicit_status"
printf 'std-bundle-benchmark negative=%s\n' "$negative_detail"

failed=0
[ "$rebuild_status" -eq 0 ] || failed=1
[ "$probe_status" -eq 0 ] || failed=1
[ "$explicit_status" -eq 0 ] || failed=1
[ "$negative_status" -ne 0 ] || failed=1
[ "$binary_before" = "$binary_after" ] || failed=1
if [ "$budget_check" -eq 1 ]; then
    python3 - "$rebuild" "$probe" <<'PY'
import sys
rebuild = float(sys.argv[1].split()[0])
check = float(sys.argv[2].split()[0])
bad = []
if rebuild > 60.0: bad.append(f"rebuild {rebuild:.3f}s > 60s")
if check > 60.0: bad.append(f"check {check:.3f}s > 60s")
if bad:
    print("std-bundle-benchmark check failed: " + "; ".join(bad), file=sys.stderr)
    sys.exit(1)
PY
    budget=$?
    [ "$budget" -eq 0 ] || failed=1
fi
exit "$failed"
