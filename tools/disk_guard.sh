#!/bin/bash
# Disk guard for the Veyra integration and hardening worktrees.
# Usage: tools/disk_guard.sh [minimum_free_gb] [path]
set -euo pipefail

minimum="${1:-120}"
path="${2:-$HOME/Documents}"
free_kb="$(df -k "$path" | awk 'NR==2 { print $4 }')"
free_gb=$((free_kb / 1024 / 1024))
echo "disk_guard: free=${free_gb}GB minimum=${minimum}GB path=${path}"

if (( free_gb < minimum )); then
    echo "disk_guard: FAIL — free space is below the reserve" >&2
    exit 1
fi

echo "disk_guard: OK"
