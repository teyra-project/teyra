#!/bin/bash
set -euo pipefail
umask 077
compiler=${1:?Teyra compiler}
artifacts=${2:?code-first projection directory}
out=${3:?new workspace directory}
fixture=$(cd "$(dirname "$0")" && pwd -P)
for value in "$compiler" "$artifacts" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
for profile in live portable; do
    project="$out/$profile"
    mkdir -p "$project/contract/src"
    cp "$fixture/client.te" "$project/main.te"
    cp "$artifacts/$profile/service.generated.te" "$project/contract/src/lib.te"
    cp "$artifacts/$profile/service.proto" "$artifacts/$profile/service.descriptor-set.pb" "$project/contract/"
    printf '%s\n' '{"workspace":{"packages":{"echo":"contract"}}}' > "$project/teyra.json"
done
cp "$fixture/wrong_dto.te" "$out/live/wrong_dto.te"
"$compiler" check "$out/live/main.te" > "$out/live-check.log" 2>&1
if "$compiler" check "$out/live/wrong_dto.te" > "$out/wrong-dto.log" 2>&1; then exit 65; fi
grep -Fq 'GrpcExamplesEcho_EchoRequest' "$out/wrong-dto.log"
grep -Fq 'GrpcExamplesEcho_EchoResponse' "$out/wrong-dto.log"
if "$compiler" check "$out/portable/main.te" > "$out/portable-control.log" 2>&1; then exit 66; fi
grep -Fq 'callGrpcTlsUnary_GrpcExamplesEcho_Echo_UnaryEcho' "$out/portable-control.log"
printf '%s\n' 'the checked live workspace imports typed calls and rejects a response DTO in the request position'
