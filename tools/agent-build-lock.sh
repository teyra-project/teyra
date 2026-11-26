#!/bin/bash
# Serialize heavy compiler builds across agent worktrees.
# Usage: tools/agent-build-lock.sh ./bin/teyra build compiler/main.te --release -o build/teyra-next
set -u
lock=${TEYRA_AGENT_BUILD_LOCK:-/tmp/teyra-compiler-build.lock}
while ! mkdir "$lock" 2>/dev/null; do
  if [[ -f "$lock/owner" ]] && ! kill -0 "$(cat "$lock/owner" 2>/dev/null)" 2>/dev/null; then
    rm -rf "$lock"
    continue
  fi
  sleep 5
done
printf '%s\n' "$$" > "$lock/owner"
trap 'rm -rf "$lock"' EXIT
"$@"
rc=$?
exit "$rc"
