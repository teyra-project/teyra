#!/bin/bash
set -euo pipefail
umask 077
compiler=${1:?Veyra compiler}
generator=${2:?Veyra protobuf generator}
schema=${3:?upstream Echo proto}
consumer=${4:?packaged client source}
out=${5:?new project directory}
for path in "$compiler" "$generator" "$schema" "$consumer" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
origin="$out/origin"
mkdir -p "$out/workspace/contract/src" "$out/workspace-tip/contract/src" "$out/locked" "$origin/src"
"$generator" --input "$schema" --output "$out/echo-v1.generated.ve"
awk '
    /^message EchoRequest \{/ { request=1 }
    request && /^  string message = 1;/ { sub(/message/, "renamed_message"); renamed++ }
    /^}/ { request=0 }
    { print }
    END { if (renamed!=1) exit 1 }
' "$schema" > "$out/echo-v2.proto"
"$generator" --input "$out/echo-v2.proto" --output "$out/echo-v2.generated.ve"

for project in workspace workspace-tip; do
    cp "$consumer" "$out/$project/main.ve"
    printf '%s\n' '{"workspace":{"packages":{"echo":"contract"}}}' > "$out/$project/veyra.json"
done
cp "$out/echo-v1.generated.ve" "$out/workspace/contract/src/lib.ve"
cp "$out/echo-v2.generated.ve" "$out/workspace-tip/contract/src/lib.ve"
cp "$consumer" "$out/locked/main.ve"
cp "$out/echo-v1.generated.ve" "$origin/src/lib.ve"
/usr/bin/git -C "$origin" -c init.templateDir= init -q --object-format=sha1
commit(){
    /usr/bin/git -C "$origin" -c core.autocrlf=false add src/lib.ve
    GIT_AUTHOR_DATE="$1" GIT_COMMITTER_DATE="$1" /usr/bin/git -C "$origin" \
        -c core.hooksPath=/dev/null -c commit.gpgSign=false -c user.name='Veyra fixture' \
        -c user.email=fixture@invalid commit -qm "$2"
}
commit '2026-11-19T03:00:00Z' 'Generated Echo contract v1'
pin=$(/usr/bin/git -C "$origin" rev-parse HEAD)
cp "$out/echo-v2.generated.ve" "$origin/src/lib.ve"
commit '2026-11-19T03:01:00Z' 'Rename the Echo request field in v2'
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
cache="$out/locked/.veyra/packages/git/echo/$pin"
test "$(/usr/bin/git -C "$cache" rev-parse HEAD)" = "$pin"
cmp "$cache/src/lib.ve" "$out/echo-v1.generated.ve"
mv "$origin" "$out/origin-offline"
test ! -e "$origin"
if "$compiler" check "$out/workspace-tip/main.ve" > "$out/tip-mismatch.log" 2>&1; then exit 66; fi
grep -Eq 'field.*message|message.*field' "$out/tip-mismatch.log"
"$compiler" check "$out/workspace/main.ve" > "$out/workspace-check.log" 2>&1
"$compiler" check "$out/locked/main.ve" > "$out/locked-offline-check.log" 2>&1
printf '%s\n' 'workspace and pinned Git contracts checked with Git origin offline'
