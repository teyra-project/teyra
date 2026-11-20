#!/bin/bash
set -euo pipefail
umask 077
compiler=${1:?Veyra compiler}
artifacts=${2:?registered unary projection directory}
out=${3:?new workspace directory}
fixture=$(cd "$(dirname "$0")" && pwd -P)
for value in "$compiler" "$artifacts" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
mkdir -p "$out/contract/src"
cp "$fixture/server.ve" "$out/main.ve"
cp "$fixture/wrong_provider.ve" "$out/wrong_provider.ve"
cp "$artifacts/service.generated.ve" "$out/contract/src/lib.ve"
cp "$artifacts/service.proto" "$artifacts/service.descriptor-set.pb" "$out/contract/"
printf '%s\n' '{"workspace":{"packages":{"echo":"contract"}}}' > "$out/veyra.json"
"$compiler" check "$out/main.ve" > "$out/workspace-check.log" 2>&1
if "$compiler" check "$out/wrong_provider.ve" > "$out/wrong-provider.log" 2>&1; then exit 65; fi
grep -Fq 'GrpcExamplesEcho_EchoRequest' "$out/wrong-provider.log"
grep -Fq 'GrpcExamplesEcho_EchoResponse' "$out/wrong-provider.log"
printf '%s\n' 'the checked workspace accepts the generated unary route and rejects the wrong reply DTO'
