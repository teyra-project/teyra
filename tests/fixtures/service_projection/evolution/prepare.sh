#!/bin/bash
set -euo pipefail
umask 077
compiler=${1:?Veyra compiler}
artifacts=${2:?checked projection artifact directory}
consumer=${3:?packaged Echo client}
out=${4:?new project directory}
for value in "$compiler" "$artifacts" "$consumer" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
origin="$out/origin"
mkdir -p "$origin/src" "$out/workspace/contract/src" "$out/workspace-tip/contract/src" "$out/locked"

copy_contract(){
    mkdir -p "$2"
    cp "$1/service.generated.ve" "$2/lib.ve"
    cp "$1/service.proto" "$1/service.descriptor-set.pb" "$2/"
}
copy_contract "$artifacts/v2" "$out/workspace/contract/src"
copy_contract "$artifacts/v3" "$out/workspace-tip/contract/src"
for project in workspace workspace-tip; do
    cp "$consumer" "$out/$project/main.ve"
    printf '%s\n' '{"workspace":{"packages":{"echo":"contract"}}}' > "$out/$project/veyra.json"
done
cp "$consumer" "$out/locked/main.ve"
/usr/bin/git -C "$origin" -c init.templateDir= init -q --object-format=sha1
commit_contract(){
    copy_contract "$artifacts/$1" "$origin/src"
    /usr/bin/git -C "$origin" -c core.autocrlf=false add src
    GIT_AUTHOR_DATE="$2" GIT_COMMITTER_DATE="$2" /usr/bin/git -C "$origin" \
        -c core.hooksPath=/dev/null -c commit.gpgSign=false -c user.name='Veyra fixture' \
        -c user.email=fixture@invalid commit -qm "$3"
}
commit_contract v2 '2026-11-19T04:00:00Z' 'Retire EchoRequest legacy sequence'
pin=$(/usr/bin/git -C "$origin" rev-parse HEAD)
commit_contract v3 '2026-11-19T04:01:00Z' 'Add label and retain the retirement reservation'
tip=$(/usr/bin/git -C "$origin" rev-parse HEAD)
test "$tip" != "$pin"
printf '%s\n' "$pin" > "$out/pin.txt"
printf '%s\n' "$tip" > "$out/origin-tip.txt"
url="file://$origin"
printf '{"workspace":{"gitPackages":{"echo":"%s"}}}\n' "$url" > "$out/locked/veyra.json"
printf '{"version":1,"git":{"echo":{"url":"%s","commit":"%s"}}}\n' "$url" "$pin" > "$out/locked/veyra.lock"

if "$compiler" check "$out/locked/main.ve" > "$out/cold-cache.log" 2>&1; then exit 65; fi
grep -Fq 'Git package cache is missing' "$out/cold-cache.log"
"$compiler" packages fetch "$out/locked" > "$out/fetch.log" 2>&1
checkout="$out/locked/.veyra/packages/git/echo/$pin"
test "$(/usr/bin/git -C "$checkout" rev-parse HEAD)" = "$pin"
cmp "$checkout/src/lib.ve" "$artifacts/v2/service.generated.ve"
cmp "$checkout/src/service.proto" "$artifacts/v2/service.proto"
cmp "$checkout/src/service.descriptor-set.pb" "$artifacts/v2/service.descriptor-set.pb"
mv "$origin" "$out/origin-offline"
if "$compiler" check "$out/workspace-tip/main.ve" > "$out/tip-mismatch.log" 2>&1; then exit 66; fi
grep -Eq 'field.*label|label.*field' "$out/tip-mismatch.log"
"$compiler" check "$out/workspace/main.ve" > "$out/workspace-check.log" 2>&1
"$compiler" check "$out/locked/main.ve" > "$out/locked-offline-check.log" 2>&1
printf '%s\n' 'code-first retired schema and descriptors matched locked Git bytes with origin offline'
