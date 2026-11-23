#!/bin/bash
# Three-slot build pool: allow up to three compiler builds while preserving
# a large RAM reserve. Usage: tools/agent-build-pool.sh ./bin/veyra build ...
set -u
root=${VEYRA_AGENT_BUILD_POOL:-/tmp/veyra-compiler-build-pool}
slots=2
acquired=""
while [[ -z "$acquired" ]]; do
  for i in $(seq 1 "$slots"); do
    if mkdir "$root-$i" 2>/dev/null; then
      printf '%s\n' "$$" > "$root-$i/owner"
      acquired="$root-$i"
      break
    fi
    if [[ -f "$root-$i/owner" ]] && ! kill -0 "$(cat "$root-$i/owner" 2>/dev/null)" 2>/dev/null; then
      rm -rf "$root-$i"
    fi
  done
  [[ -z "$acquired" ]] && sleep 3
done
trap 'rm -rf "$acquired"' EXIT
"$@"
rc=$?
exit "$rc"
