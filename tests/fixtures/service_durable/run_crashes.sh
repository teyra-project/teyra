#!/bin/bash
set -eu
worker=${1:?worker binary required}; tmp=$(mktemp -d "${TMPDIR:-/tmp}/teyra-crash.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
for mode in before missing accept pending commit replay business business-replay; do
  rc=0; "$worker" "$tmp/service.db" "$mode" || rc=$?
  case "$mode" in before|accept|commit|business) [[ "$rc" == 137 ]];; *) [[ "$rc" == 0 ]];; esac
  echo "$mode $rc"
done
