#!/usr/bin/env bash
# LLVM encodes module paths in symbols as well as in debug records. Run a
# release step against the committed tree outside the developer's home.
set -euo pipefail
if [[ $# -eq 0 ]]; then
  echo 'Usage: bash tools/release/clean-source.sh <command> [arguments ...]' >&2
  exit 2
fi
cd "$(git rev-parse --show-toplevel)"
parent=/tmp
if [[ ${RUNNER_OS:-} == Windows ]]; then
  parent=$(cygpath -u "$RUNNER_TEMP")
fi
work=$(mktemp -d "$parent/teyra-source-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
git archive HEAD -- compiler extensions/jsx native runtime std tools third_party LICENSE THIRD_PARTY.md |
  tar -xf - -C "$work"
# Use a subshell so the cleanup also works on Windows. Callers pass absolute
# paths for all inputs and outputs that survive the command.
(
  cd "$work"
  mkdir -p .tmp
  # Node on Windows consults TEMP/TMP. Clang and the linker may embed
  # the working directory of a build step in their output.
  scratch="$PWD/.tmp"
  if [[ ${RUNNER_OS:-} == Windows ]]; then
    scratch=$(cygpath -aw "$scratch")
  fi
  export TMPDIR="$scratch" TMP="$scratch" TEMP="$scratch"
  "$@"
)
