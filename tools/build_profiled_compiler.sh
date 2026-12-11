#!/bin/bash
# Optional LLVM profile-guided build of the self-hosted compiler.
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 ]]; then
    printf '%s\n' 'usage: build_profiled_compiler.sh <seed compiler> <new output directory> [source checkout]' >&2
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
profile_jobs=()
profile_work=
profile_published=0
cleanup_profile_build() {
    if [[ ${#profile_jobs[@]} -gt 0 ]]; then
        kill "${profile_jobs[@]}" 2>/dev/null || true
        wait "${profile_jobs[@]}" 2>/dev/null || true
    fi
    if [[ -n $profile_work ]]; then
        rm -rf -- "$profile_work"
    fi
    if [[ $profile_published == 0 ]]; then
        rmdir "$profile_output" 2>/dev/null || true
    fi
}
trap cleanup_profile_build EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

profile_work=$(mktemp -d "$profile_output/.profile.XXXXXXXX")
profile_source=$profile_work/source
profile_training=$profile_work/training
profile_sdk_cache=$profile_work/sdk
profile_raw=$profile_work/profiles
mkdir "$profile_source" "$profile_training" "$profile_sdk_cache" "$profile_raw"

# Snapshot compiler inputs and training fixtures, including local changes to
# tracked sources. The seed and its companion bundle are reused in place.
git -C "$profile_root" ls-files -z -- compiler extensions std native runtime tools examples tests |
    tar -C "$profile_root" --null -T - -cf "$profile_work/sources.tar"
tar -xf "$profile_work/sources.tar" -C "$profile_source"
rm -- "$profile_work/sources.tar"

cd "$profile_source"
unset LLVM_PROFILE_FILE TEYRA_SDK_PRECOMPUTE
printf '%s\n' 'Capturing the compiler LLVM inputs'
TEYRA_CACHE=1 "$profile_seed" build compiler/main.te --prod -o "$profile_work/bootstrap"

profile_native=(compiler/.teyra/build/.entry-*/native)
if [[ ${#profile_native[@]} -ne 1 || ! -f ${profile_native[0]}/program.ll ]]; then
    printf '%s\n' 'the bootstrap build did not preserve one compiler LLVM module' >&2
    exit 1
fi
profile_ir=${profile_native[0]}/program.ll
profile_runtime=("${profile_native[0]}/ffi.o" "${profile_native[0]}/runtime.o")
profile_macos_sdk=${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}
profile_flags=(-isysroot "$profile_macos_sdk")
"$profile_llvm/opt" -passes=mem2reg "$profile_ir" -o "$profile_work/compiler.bc"

printf '%s\n' 'Building the instrumented compiler'
"$profile_clang" "${profile_flags[@]}" -x ir -O3 -g -c -fprofile-generate -fprofile-update=atomic \
    "$profile_work/compiler.bc" -o "$profile_training/compiler.o"
"$profile_clang" "${profile_flags[@]}" -fprofile-generate -Wl,-dead_strip \
    "$profile_training/compiler.o" "${profile_runtime[@]}" -lm -o "$profile_training/teyra"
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
TEYRA_SDK_PRECOMPUTE=1 run_profile_case declarations check compiler/main.te
run_profile_case self build compiler/main.te --prod -o "$profile_work/trained-self"
run_profile_case jsx emit-ir tests/fixtures/native_jsx/main.te -o "$profile_work/jsx.ll"
run_profile_case ui emit-ir tests/fixtures/compiler_profile/platform-ui/main.te -o "$profile_work/ui.ll"
run_profile_case dev build tests/fixtures/compiler_profile/modules/main.te --dev -o "$profile_work/modules"
run_profile_case references check compiler/tests/global_field_writeback_reference_selftest.te
run_profile_case predicate emit-ir \
    tests/fixtures/predicate_types/imported_guards_and_explicit_generic_contracts_keep_parameter_indices_project/main.te \
    -o "$profile_work/predicate.ll"
"$profile_llvm/llvm-profdata" merge "$profile_raw/"*.profraw -o "$profile_work/compiler.profdata"

printf '%s\n' 'Building the profiled compiler'
"$profile_clang" "${profile_flags[@]}" -x ir -O3 -g -c -emit-llvm \
    "-fprofile-use=$profile_work/compiler.profdata" -Werror=profile-instr-out-of-date \
    "$profile_work/compiler.bc" -o "$profile_work/optimized.bc"
profile_partitions=$(getconf _NPROCESSORS_ONLN || printf '%s\n' 12)
if [[ $profile_partitions -gt 18 ]]; then
    profile_partitions=18
fi
"$profile_helper" weighted "$profile_work/optimized.bc" "$profile_work/unit-" "$profile_partitions"

wait_for_profile_jobs() {
    if [[ ${#profile_jobs[@]} -eq 0 ]]; then
        return 0
    fi
    local profile_status=0
    local profile_pid
    for profile_pid in "${profile_jobs[@]}"; do
        wait "$profile_pid" || profile_status=$?
    done
    profile_jobs=()
    return "$profile_status"
}
profile_objects=()
for ((profile_unit = 0; profile_unit < profile_partitions; profile_unit++)); do
    profile_object=$profile_work/unit-$profile_unit.o
    "$profile_clang" "${profile_flags[@]}" -x ir -O3 -g -c -Xclang -disable-llvm-passes \
        "$profile_work/unit-$profile_unit" -o "$profile_object" &
    profile_jobs+=("$!")
    profile_objects+=("$profile_object")
    if [[ ${#profile_jobs[@]} -eq 12 ]]; then
        wait_for_profile_jobs
    fi
done
wait_for_profile_jobs

profile_release=$profile_work/release
mkdir "$profile_release"
"$profile_clang" "${profile_flags[@]}" -Wl,-dead_strip \
    "${profile_objects[@]}" "${profile_runtime[@]}" -lm -o "$profile_release/teyra"
dsymutil "$profile_release/teyra" -o "$profile_release/teyra.dSYM"
codesign --verify --strict "$profile_release/teyra"
"$profile_release/teyra" --version

profile_sha256() {
    shasum -a 256 -- "$1" | cut -d ' ' -f 1
}
profile_binary_digest=$(profile_sha256 "$profile_release/teyra")
profile_seed_digest=$(profile_sha256 "$profile_seed")
profile_llvm_digest=$(profile_sha256 "$profile_ir")
profile_data_digest=$(profile_sha256 "$profile_work/compiler.profdata")
printf '{\n  "compiler_sha256": "%s",\n  "seed_sha256": "%s",\n  "llvm_sha256": "%s",\n  "profile_sha256": "%s"\n}\n' \
    "$profile_binary_digest" "$profile_seed_digest" "$profile_llvm_digest" "$profile_data_digest" \
    > "$profile_release/profile-receipt.json"
mv "$profile_release/teyra" "$profile_release/teyra.dSYM" "$profile_release/profile-receipt.json" "$profile_output/"
cd "$profile_output"
profile_published=1
printf 'Built %s/teyra\n' "$profile_output"
