#!/bin/bash
set -eu
compiler=${1:?compiler}; declarations=${2:?generated contract}; sample=${3:?codec sample}; output=${4:?output}
mkdir -p "$output/workspace/contract/src" "$output/repository/src" "$output/git"
cp "$declarations" "$output/workspace/contract/src/lib.ve"
sed 's#"./service.generated.ve"#"echo"#' "$sample" > "$output/workspace/main.ve"
cp "$output/workspace/main.ve" "$output/git/main.ve"
printf '%s\n' '{"workspace":{"packages":{"echo":"contract"}}}' > "$output/workspace/veyra.json"
"$compiler" run "$output/workspace/main.ve" --memory-check
cp "$declarations" "$output/repository/src/lib.ve"
git -C "$output/repository" init -q
git -C "$output/repository" add src/lib.ve
git -C "$output/repository" -c user.name='Veyra fixture' -c user.email=fixture@invalid commit -qm 'Generated service contract'
revision=$(git -C "$output/repository" rev-parse HEAD)
url="file://$output/repository"
printf '{"workspace":{"gitPackages":{"echo":"%s"}}}\n' "$url" > "$output/git/veyra.json"
printf '{"version":1,"git":{"echo":{"url":"%s","commit":"%s"}}}\n' "$url" "$revision" > "$output/git/veyra.lock"
"$compiler" packages fetch "$output/git"
"$compiler" run "$output/git/main.ve" --memory-check
cache="$output/git/.veyra/packages/git/echo/$revision/src/lib.ve"
printf '\n// tampered generated contract\n' >> "$cache"
rc=0; "$compiler" check "$output/git/main.ve" > "$output/dirty-rejection.log" 2>&1 || rc=$?
test "$rc" != 0
rg 'tracked changes|modified|dirty|clean|uncommitted' "$output/dirty-rejection.log"
echo 'generated workspace and pinned Git service imports passed; dirty cache rejected'
