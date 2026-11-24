#!/bin/sh
# Fail-closed host wrapper for the Direct3D 12 native CI job.
#
# The macOS development host has no Windows SDK, D3D12 headers or MSVC linker.
# It must never pretend to compile or run the D3D12 provider. The actual
# compile/link work lives in d3d12_windows_ci.ps1 and runs on a Windows host.
set -eu

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        if command -v pwsh >/dev/null 2>&1; then
            exec pwsh -NoProfile -File "$(dirname "$0")/d3d12_windows_ci.ps1" "$@"
        fi
        echo "Windows toolchain required: PowerShell (pwsh) was not found" >&2
        exit 1
        ;;
    *)
        echo "Windows toolchain required: Direct3D 12 native compilation needs MSVC and the Windows SDK; this host is $(uname -s)." >&2
        echo "Run tools/gpu/d3d12_windows_ci.ps1 on Windows CI. No local D3D12 build or execution is claimed." >&2
        exit 1
        ;;
esac
