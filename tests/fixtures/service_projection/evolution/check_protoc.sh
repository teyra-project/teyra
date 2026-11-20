#!/bin/bash
set -euo pipefail
umask 077
protoc=${1:?pinned protoc 36.2}
artifacts=${2:?checked projection artifact directory}
out=${3:?new descriptor evidence directory}
mkdir "$out"
test "$("$protoc" --version)" = 'libprotoc 36.2'
for revision in v1 v2 v3; do
    "$protoc" -I "$artifacts/$revision" \
        --descriptor_set_out="$out/$revision.pb" "$artifacts/$revision/service.proto"
    cmp "$out/$revision.pb" "$artifacts/$revision/service.descriptor-set.pb"
done
"$protoc" -I "$artifacts/v1" --encode=grpc.examples.echo.EchoRequest "$artifacts/v1/service.proto" \
    > "$out/v1-retired-field.bin" <<'TEXTPROTO'
message: "retired wire case"
legacy_sequence: 77
TEXTPROTO
printf '%s\n' 'protoc matched all three emitted descriptor sets byte for byte'
