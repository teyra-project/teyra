#!/bin/bash
# Private driver for build_profiled_compiler.sh. Keep the seed's native build,
# symbol generation and machine stack validation in charge of both binaries.
set -euo pipefail

root=$(cd "$(dirname "$0")" && pwd)
phase=${0##*/}
bin=$root/companions
cc=$bin/llvm/clang
sdk=${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}
case "$phase" in
    clang-gen) flags=(-fprofile-generate -fprofile-update=atomic) ;;
    clang-use) flags=("-fprofile-use=$root/compiler.profdata" -Werror=profile-instr-out-of-date) ;;
    *) echo 'use build_profiled_compiler.sh to run this driver' >&2; exit 2 ;;
esac
work=$root/$phase.parts

if [[ ${1:-} != -x || ${2:-} != ir ]]; then
    # The first unit has the name requested by the seed. Include each other
    # unit in its normal link command. Only the training link needs profile
    # registration data that dead stripping would discard after the split.
    link=()
    for arg in "$@"; do
        case "$arg" in
            */program.o)
                link+=("$arg")
                read -r parts < "$work/count"
                for ((i = 1; i < parts; i++)); do link+=("$work/unit-$i.o"); done
                if [[ $phase == clang-gen ]]; then link+=(-fprofile-generate); fi ;;
            -Wl,-dead_strip)
                if [[ $phase != clang-gen ]]; then link+=("$arg"); fi ;;
            *) link+=("$arg") ;;
        esac
    done
    exec "$cc" -isysroot "$sdk" "${link[@]}"
fi

mkdir "$work"
args=()
input=
object=
measured=0
while (( $# )); do
    case "$1" in
        */program.ll) input=$1 ;;
        -o) shift; object=$1 ;;
        -fstack-usage) measured=1 ;;
        *) args+=("$1") ;;
    esac
    shift
done
if [[ $measured != 1 || ! -f $input || $object != */program.o ]]; then
    echo 'expected a checked, single-module compiler build' >&2
    exit 1
fi
sha=$(shasum -a 256 < "$input" | cut -d ' ' -f 1)
printf '%s\n' "$sha" > "$work/ir.sha256"
if [[ $phase == clang-use ]]; then
    cmp "$root/clang-gen.parts/ir.sha256" "$work/ir.sha256"
fi
"$bin/llvm/opt" -passes=mem2reg "$input" -o "$work/input.bc"
# Only the parallel CLI build creates this marker. Its parent publishes
# the merged profile by rename after every training process has succeeded.
if [[ $phase == clang-use && -f $root/await-profile ]]; then
    until [[ -s $root/compiler.profdata ]]; do
        if (( SECONDS > 1800 )); then echo 'timed out waiting for the compiler profile' >&2; exit 1; fi
        sleep 0.2
    done
fi
"$cc" -isysroot "$sdk" "${args[@]}" -emit-llvm "${flags[@]}" "$work/input.bc" -o "$work/optimized.bc"
parts=$(getconf _NPROCESSORS_ONLN || echo 12)
helper=$bin/teyra-llvm-release
mode=weighted
limit=12
case $("$helper" --version) in
    teyra-llvm-release/v4\ *) mode=weighted-checked; limit=$("$helper" --compact-workers) ;;
    teyra-llvm-release/v3\ *) limit=$("$helper" --compact-workers) ;;
esac
[[ $limit =~ ^[1-9][0-9]?$ ]] && (( limit <= 64 )) || exit 1
if (( parts > limit )); then parts=$limit; fi
"$helper" "$mode" "$work/optimized.bc" "$work/unit-" "$parts"

pids=()
reports=()
stop_workers() {
    if (( ${#pids[@]} )); then
        kill "${pids[@]}" 2>/dev/null || true
        wait "${pids[@]}" 2>/dev/null || true
    fi
}
trap stop_workers EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for ((i = 0; i < parts; i++)); do
    "$cc" -isysroot "$sdk" "${args[@]}" -Xclang -disable-llvm-passes -fstack-usage \
        -mllvm -global-isel -mllvm -global-isel-abort=0 -mllvm -misched-limit=16 \
        "$work/unit-$i" -o "$work/unit-$i.o" &
    pids+=("$!")
    reports+=("$work/unit-$i.su")
done
for i in "${!pids[@]}"; do
    wait "${pids[i]}"
    unset 'pids[i]'
    [[ -s ${reports[i]} ]] || { echo "missing machine stack report for unit $i" >&2; exit 1; }
done
cat "${reports[@]}" > "${object%.o}.su"
mv "$work/unit-0.o" "$object"
printf '%s\n' "$parts" > "$work/count"
