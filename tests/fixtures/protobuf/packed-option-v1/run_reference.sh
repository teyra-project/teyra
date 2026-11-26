#!/bin/bash
set -euo pipefail
umask 077
protoc=${1:?pinned protoc executable}
generator=${2:?Teyra protobuf generator}
verify=${3:?Teyra generated codec verifier}
fixture=${4:?fixture directory}
out=${5:?new result directory}
for path in "$protoc" "$generator" "$verify" "$fixture" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
test "$("$protoc" --version)" = 'libprotoc 36.2'
(
    cd "$fixture"
    "$protoc" --encode=packed.options.v1.Sample sample.proto < sample.textproto > "$out/sample.protoc.bin"
    { cat sample.textproto; printf '%s\n' 'future_label: "newer-sender"'; } |
        "$protoc" --encode=packed.options.v1.Sample newer.proto > "$out/newer.protoc.bin"
    "$protoc" --descriptor_set_out="$out/sample.descriptor.pb" sample.proto
)
for name in sample.protoc.bin newer.protoc.bin sample.descriptor.pb; do
    cmp "$out/$name" "$fixture/$name"
done

mkdir "$out/first" "$out/second"
"$generator" --input "$fixture/sample.proto" --output "$out/first/sample.generated.te"
(cd "$fixture" && "$generator" --input sample.proto --output "$out/second/sample.generated.te")
cmp "$out/first/sample.generated.te" "$out/second/sample.generated.te"
cmp "$out/first/sample.generated.te" "$fixture/sample.generated.te"
"$generator" --input "$fixture/sample.proto" --output "$out/first/sample.generated.te" --check
printf '%s\n' '// stale binding' > "$out/stale.te"
if "$generator" --input "$fixture/sample.proto" --output "$out/stale.te" --check > "$out/stale.log" 2>&1; then exit 65; fi
grep -Fxq 'generated Teyra protobuf bindings are stale' "$out/stale.log"
test "$(cat "$out/stale.te")" = '// stale binding'
printf '%s\n' 'generation is deterministic and check leaves stale files untouched'

"$verify" "$fixture" "$out"
(
    cd "$fixture"
    "$protoc" --decode=packed.options.v1.Sample newer.proto < "$out/newer.protoc.bin" > "$out/newer.reference.txt"
    "$protoc" --decode=packed.options.v1.Sample newer.proto < "$out/newer.roundtrip.bin" > "$out/newer.roundtrip.txt"
)
cmp "$out/newer.reference.txt" "$out/newer.roundtrip.txt"
grep -Fxq 'future_label: "newer-sender"' "$out/newer.roundtrip.txt"
printf '%s\n' 'protoc decoded identical data from the newer sender and the Teyra relay'

mkdir "$out/controls"
cd "$out/controls"
control(){
    local name=$1 verdict=$2 field=$3 protoc_ok=no generator_ok=no
    printf 'syntax = "proto3"; message Child {} message Sample { %s }\n' "$field" > "$name.proto"
    if "$protoc" --descriptor_set_out="$name.pb" "$name.proto" > "$name.protoc.log" 2>&1; then protoc_ok=yes; fi
    if "$generator" --input "$name.proto" --output "$name.te" > "$name.generator.log" 2>&1; then generator_ok=yes; fi
    if [[ "$protoc_ok" != "$verdict" || "$generator_ok" != "$verdict" ]]; then
        cat "$name.protoc.log" "$name.generator.log" >&2
        printf '%s expected %s, protoc %s, Teyra %s\n' "$name" "$verdict" "$protoc_ok" "$generator_ok" >&2
        return 1
    fi
    if [[ "$verdict" == no ]]; then test ! -e "$name.te"; fi
    printf '%s %s\n' "$name" "$verdict"
}
control repeated-string-false yes 'repeated string values = 1 [packed = false];'
control singular-false yes 'int32 value = 1 [packed = false];'
control repeated-message-false yes 'repeated Child values = 1 [packed = false];'
control map-false yes 'map<string, int32> values = 1 [packed = false];'
control oneof-false yes 'oneof selection { int32 value = 1 [packed = false]; }'
control repeated-string-true no 'repeated string values = 1 [packed = true];'
control singular-true no 'int32 value = 1 [packed = true];'
control repeated-message-true no 'repeated Child values = 1 [packed = true];'
control map-true no 'map<string, int32> values = 1 [packed = true];'
control oneof-true no 'oneof selection { int32 value = 1 [packed = true]; }'
control duplicate no 'repeated int32 values = 1 [packed = true, packed = false];'
control non-boolean no 'repeated int32 values = 1 [packed = 1];'
control quoted-boolean no 'repeated int32 values = 1 [packed = "false"];'
