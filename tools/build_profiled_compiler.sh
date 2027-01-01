#!/bin/bash
# Optional LLVM profile-guided build of the self-hosted compiler.
set -euo pipefail

# --parallel overlaps the second seed build with training. It needs space for
# two working trees and enough memory for two compiler front ends at once.
profile_parallel=0
if [[ ${1:-} == --parallel ]]; then profile_parallel=1; shift; fi
if [[ $# -lt 2 || $# -gt 3 ]]; then
    printf '%s\n' 'usage: build_profiled_compiler.sh [--parallel] <seed compiler> <new output directory> [source checkout]' >&2
    exit 2
fi
if [[ $(uname -s) != Darwin || $(uname -m) != arm64 ]]; then
    printf '%s\n' 'the profiled compiler build requires an Apple Silicon Mac' >&2
    exit 2
fi

profile_seed=$(realpath "$1")
profile_root=$(realpath "${3:-$(dirname "$0")/..}")
profile_directory=$(dirname "$2")
mkdir -p "$profile_directory"
profile_output=$(realpath "$profile_directory")/$(basename "$2")
profile_companions=$(dirname "$profile_seed")
profile_llvm=$profile_companions/llvm
profile_helper=$profile_companions/teyra-llvm-release
profile_clang=$profile_llvm/clang
for profile_tool in "$profile_seed" "$profile_helper" "$profile_clang" "$profile_llvm/opt" "$profile_llvm/llvm-profdata"; do
    if [[ ! -x "$profile_tool" ]]; then
        printf 'missing executable %s\n' "$profile_tool" >&2
        exit 2
    fi
done

mkdir "$profile_output"
profile_work=
profile_published=0
profile_jobs=()
cleanup_profile_build() {
    if (( ${#profile_jobs[@]} )); then
        trap '' INT TERM HUP USR1
        local pid
        for pid in "${!profile_jobs[@]}"; do
            kill -TERM -- "-$pid" 2>/dev/null || true
        done
        sleep 1
        for pid in "${!profile_jobs[@]}"; do
            kill -KILL -- "-$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        done
    fi
    if [[ -n $profile_work ]]; then
        # Finder can create .DS_Store while the temporary tree is being
        # removed. Retry once, only for this invocation's private directory.
        rm -rf -- "$profile_work" 2>/dev/null || rm -rf -- "$profile_work"
    fi
    if [[ $profile_published == 0 ]]; then
        rmdir "$profile_output" 2>/dev/null || true
    fi
}
trap cleanup_profile_build EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
if (( profile_parallel )); then
    trap 'exit 129' HUP
    trap 'exit 1' USR1
fi

# Give each background job its own process group, including the seed's
# compiler and Clang descendants. A failure must interrupt a wait on a
# different job even on macOS Bash 3.2, which has no wait -n.
profile_start() {
    local group=$1
    shift
    if (( !profile_parallel )); then "$@"; return; fi
    set -m
    (
        set +m
        trap 'if (( $? != 0 )); then kill -USR1 "$$" 2>/dev/null || true; fi' EXIT
        "$@"
    ) &
    profile_jobs[$!]=$group
    set +m
}
profile_wait() {
    local pid
    for pid in "${!profile_jobs[@]}"; do
        if [[ ${profile_jobs[pid]} == "$1" ]]; then
            wait "$pid"
            unset 'profile_jobs[pid]'
        fi
    done
}

profile_work=$(mktemp -d "$profile_output/.profile.XXXXXXXX")
profile_source=$profile_work/source
profile_training=$profile_work/training
profile_sdk_cache=$profile_work/sdk
profile_raw=$profile_work/profiles
mkdir "$profile_source" "$profile_training" "$profile_sdk_cache" "$profile_raw"

# Snapshot tracked and new non-ignored inputs. Deleted files are absent
# from the checkout and must not be resurrected from the git index.
git -C "$profile_root" ls-files --cached --others --exclude-standard -z -- compiler extensions std native runtime tools tests |
    while IFS= read -r -d '' path; do
        if [[ -f "$profile_root/$path" || -L "$profile_root/$path" ]]; then printf '%s\0' "$path"; fi
    done | tar -C "$profile_root" --null -T - -cf "$profile_work/sources.tar"
tar -xf "$profile_work/sources.tar" -C "$profile_source"
profile_cases=$profile_source
profile_driver=$profile_source/tools/profile_compiler_clang.sh
if (( profile_parallel )); then
    # Keep both seed invocations on the same absolute paths for the IR
    # comparison. Training takes a separate compiler/.teyra build lock.
    profile_cases=$profile_work/cases
    mkdir "$profile_cases"
    tar -xf "$profile_work/sources.tar" -C "$profile_cases"
    # A separate source checkout may predate the wait for the merged profile.
    profile_driver=$(dirname "$0")/profile_compiler_clang.sh
fi
rm -- "$profile_work/sources.tar"
ln -s "$profile_companions" "$profile_work/companions"
for phase in clang-gen clang-use; do
    install -m 755 "$profile_driver" "$profile_work/$phase"
done
cd "$profile_source"
unset LLVM_PROFILE_FILE TEYRA_SDK_PRECOMPUTE TEYRA_CLANG
build_profile_stage() {
    local driver=$1
    local destination=$2
    TEYRA_CACHE=0 TEYRA_SDK_CACHE=off TEYRA_CLANG="$profile_work/$driver" \
        "$profile_seed" build compiler/main.te --prod -o "$destination"
    [[ -s "$profile_work/$driver.parts/count" ]]
}
printf '%s\n' 'Building the instrumented compiler'
profile_start instrument build_profile_stage clang-gen "$profile_training/teyra"
profile_wait instrument
# The use phase compares the IR digests, but does not consume any generated
# objects or bitcode. Reclaim the temporary build before training on itself.
profile_gen_parts=$profile_work/clang-gen.parts
mv "$profile_gen_parts/ir.sha256" "$profile_work/gen.sha256"
rm -rf -- "$profile_gen_parts" "$profile_source/compiler/.teyra"
mkdir "$profile_gen_parts"
mv "$profile_work/gen.sha256" "$profile_gen_parts/ir.sha256"
for profile_companion in std llvm ld64.lld libteyra_ui_native.dylib teyra-llvm-release; do
    if [[ -e "$profile_companions/$profile_companion" ]]; then
        ln -s "$profile_companions/$profile_companion" "$profile_training/$profile_companion"
    fi
done

run_profile_case() {
    local profile_case=$1
    shift
    printf 'Collecting the %s profile\n' "$profile_case"
    LLVM_PROFILE_FILE="$profile_raw/$profile_case-%2m.profraw" TEYRA_SDK_CACHE="$profile_sdk_cache" \
        "$profile_training/teyra" "$@"
    local profile_files=("$profile_raw/$profile_case-"*.profraw)
    [[ -s ${profile_files[0]} ]]
}
train_self() {
    run_profile_case self build compiler/main.te --prod -o "$profile_work/trained-self"
    rm -rf -- "$profile_cases/compiler/.teyra" "$profile_work/trained-self" "$profile_work/trained-self.dSYM"
}
train_examples() {
    run_profile_case jsx emit-ir tests/fixtures/native_jsx/main.te -o "$profile_work/jsx.ll"
    run_profile_case ui emit-ir tests/fixtures/compiler_profile/platform-ui/main.te -o "$profile_work/ui.ll"
    run_profile_case dev build tests/fixtures/compiler_profile/modules/main.te --dev -o "$profile_work/modules"
    # Exercise the CLI's second-process path, including a checked dependency
    # through a closure and an argument supplied by the declaration.
    mkdir "$profile_work/revision"
    local profile_revision=$profile_work/revision/main.te
    cat > "$profile_revision" <<'EOF'
import { print } from "std/io";

fn calculate(value: int, extra: int = 1): int => value * 2 + extra;

fn apply(transform: fn(int): int): int => transform(20);

fn main(): int {
    print(apply((value: int): int => calculate(value)));
    return 0;
}
EOF
    run_profile_case dev-base build "$profile_revision" --dev -o "$profile_work/revision/probe"
    sed 's/extra: int = 1/extra: int = 2/' "$profile_revision" > "$profile_revision.next"
    mv "$profile_revision.next" "$profile_revision"
    run_profile_case dev-edit build "$profile_revision" --dev -o "$profile_work/revision/probe"
    [[ "$("$profile_work/revision/probe")" == 42 ]]
    run_profile_case references check compiler/tests/global_field_writeback_reference_selftest.te
    run_profile_case predicate emit-ir \
        tests/fixtures/predicate_types/imported_guards_and_explicit_generic_contracts_keep_parameter_indices_project/main.te \
        -o "$profile_work/predicate.ll"
}

profile_release=$profile_work/release
mkdir "$profile_release"
if (( profile_parallel )); then
    printf '%s\n' 'Preparing the profiled compiler during training'
    : > "$profile_work/await-profile"
    profile_start release build_profile_stage clang-use "$profile_release/teyra"
    cd "$profile_cases"
fi
TEYRA_SDK_PRECOMPUTE=1 profile_start sdk run_profile_case declarations check compiler/main.te
profile_wait sdk
profile_start training train_self
profile_start training train_examples
profile_wait training
"$profile_llvm/llvm-profdata" merge "$profile_raw/"*.profraw -o "$profile_work/merged.profdata"
[[ -s "$profile_work/merged.profdata" ]]
mv "$profile_work/merged.profdata" "$profile_work/compiler.profdata"

# The merged profile is the only training input required from now on.
rm -rf -- "$profile_training" "$profile_raw" "$profile_sdk_cache"
if (( profile_parallel )); then
    profile_wait release
else
    printf '%s\n' 'Building the profiled compiler'
    build_profile_stage clang-use "$profile_release/teyra"
fi
codesign --verify --strict "$profile_release/teyra"
"$profile_release/teyra" --version

profile_sha256() {
    shasum -a 256 -- "$1" | cut -d ' ' -f 1
}
profile_binary_digest=$(profile_sha256 "$profile_release/teyra")
profile_seed_digest=$(profile_sha256 "$profile_seed")
profile_llvm_digest=$(cat "$profile_work/clang-use.parts/ir.sha256")
profile_data_digest=$(profile_sha256 "$profile_work/compiler.profdata")
printf '{\n  "compiler_sha256": "%s",\n  "seed_sha256": "%s",\n  "llvm_sha256": "%s",\n  "profile_sha256": "%s"\n}\n' \
    "$profile_binary_digest" "$profile_seed_digest" "$profile_llvm_digest" "$profile_data_digest" \
    > "$profile_release/profile-receipt.json"
# The driver marked the symbol bundle with the training directory. Validate
# that marker and make it identify the executable at its final location.
profile_marker="$profile_release/teyra.dSYM/.teyra-debug-bundle"
if [[ -e $profile_marker ]]; then
    [[ -f $profile_marker && ! -L $profile_marker ]]
    printf 'TEYRA-DEBUG-BUNDLE-1\n%s\n' "$profile_release/teyra" | cmp - "$profile_marker"
    printf 'TEYRA-DEBUG-BUNDLE-1\n%s\n' "$profile_output/teyra" > "$profile_marker"
fi
mv "$profile_release/teyra" "$profile_release/teyra.dSYM" "$profile_release/profile-receipt.json" "$profile_output/"
cd "$profile_output"
profile_published=1
printf 'Built %s/teyra\n' "$profile_output"
