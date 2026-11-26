#!/bin/sh
# Compiler iteration benchmark. Copies the source tree to a scratch project,
# builds a development compiler, then measures three rebuild scenarios:
#   warm:        no source change
#   module-edit: one compiler module gains a comment
#   std-add:     one new std module is registered and the embedded bundle is
#                regenerated before the rebuild
# The copy is removed on exit. Use --check to assert the documented budgets.
set -u
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
compiler=${TEYRA:-"$root/bin/teyra"}
work=""
check=0
units=16
while [ "$#" -gt 0 ]; do
    case $1 in
        --compiler) compiler=$2; shift 2 ;;
        --work) work=$2; shift 2 ;;
        --units) units=$2; shift 2 ;;
        --check) check=1; shift ;;
        -h|--help) echo "usage: $0 [--compiler PATH] [--work NEW-DIR] [--units N] [--check]" >&2; exit 0 ;;
        *) echo "benchmark: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$work" ]; then
    work=$(mktemp -d "${TMPDIR:-/tmp}/teyra-compiler-bench.XXXXXX") || exit 2
    cleanup=1
else
    mkdir -p "$work" || exit 2
    cleanup=0
fi
project=$work/project
mkdir -p "$project" || exit 2
for part in compiler std extensions native tools runtime; do
    cp -R "$root/$part" "$project/$part" || exit 2
done
if [ "$cleanup" -eq 1 ]; then
    trap 'rm -rf "$work"' EXIT
fi

now() { python3 -c 'import time; print(time.time())'; }
since() { python3 -c 'import sys,time; print(f"{time.time()-float(sys.argv[1]):.3f}")' "$1"; }

build_dev() {
    /usr/bin/time -l "$compiler" build "$project/compiler/main.te" --dev --split-ir "$units" -o "$work/teyra-dev" >/dev/null 2>"$work/build.time"
    status=$?
    if [ "$status" -ne 0 ]; then
        echo "build failed:" >&2
        cat "$work/build.time" >&2
        exit 1
    fi
    real=$(awk '/ real /{print $1}' "$work/build.time")
    user=$(awk '/ user /{print $1}' "$work/build.time")
    rss=$(awk '/maximum resident set size/{print $1}' "$work/build.time")
    printf '%s %s %s\n' "$real" "$user" "$rss"
}

cold=$(build_dev)
warm=$(build_dev)
python3 - "$project/compiler/version.te" <<'PY'
import sys
path = sys.argv[1]
with open(path, encoding="utf-8") as handle:
    text = handle.read()
if '0.105.0' not in text:
    raise SystemExit("benchmark version literal is missing")
with open(path, "w", encoding="utf-8") as handle:
    handle.write(text.replace('0.105.0', '0.105.1', 1))
PY
module_edit=$(build_dev)
cat > "$project/std/benchmark_probe.te" <<'TEYRA'
export fn benchmarkProbe(): int => 7;
TEYRA
python3 - "$project/tools/standard_exports.json" <<'PY'
import json, sys
path = sys.argv[1]
with open(path, encoding="utf-8") as handle:
    rows = json.load(handle)
rows.append({"path": "std/benchmark_probe", "exports": ["benchmarkProbe"]})
with open(path, "w", encoding="utf-8") as handle:
    json.dump(rows, handle, ensure_ascii=False, indent=2)
    handle.write("\n")
PY
gen_start=$(now)
"$compiler" run "$project/tools/generate_sources.te" -- --project "$project" --standard >/dev/null 2>"$work/generate.err" || {
    echo "std bundle generation failed:" >&2
    cat "$work/generate.err" >&2
    exit 1
}
std_generate=$(since "$gen_start")
std_add=$(build_dev)

printf 'compiler-benchmark cold="%s" warm="%s" module_edit="%s" std_add="%s" std_generate_s=%s units=%s\n' \
    "$cold" "$warm" "$module_edit" "$std_add" "$std_generate" "$units"

failed=0
if [ "$check" -eq 1 ]; then
    python3 - "$warm" "$module_edit" "$std_add" <<'PY'
import sys
warm, module_edit, std_add = (float(value.split()[0]) for value in sys.argv[1:4])
bad = []
if warm > 10.0: bad.append(f"warm {warm:.3f}s > 10s")
if module_edit > 60.0: bad.append(f"module edit {module_edit:.3f}s > 60s")
if std_add > 60.0: bad.append(f"std add {std_add:.3f}s > 60s")
if bad:
    print("compiler-benchmark check failed: " + "; ".join(bad), file=sys.stderr)
    sys.exit(1)
PY
    failed=$?
fi
exit "$failed"
