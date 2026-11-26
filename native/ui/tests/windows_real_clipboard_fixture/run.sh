#!/bin/sh
# Test against an installed Windows UI DLL without using the user's display.
set -eu
if [ "$(uname -s)" != Linux ]; then
    printf '%s\n' 'This test requires Linux and a private Xvfb display.' >&2
    exit 1
fi
if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
    printf '%s\n' 'Usage: run.sh /absolute/path/to/teyra_ui_native.dll' >&2
    exit 2
fi
fixture_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/teyra-windows-clipboard.XXXXXXXX")
trap 'rm -rf -- "$test_dir"' EXIT HUP INT TERM
cp "$fixture_dir/ui.c" "$fixture_dir/peer.c" "$fixture_dir/bcryptprimitives.c" "$fixture_dir/test.py" "$test_dir/"
cp "$1" "$test_dir/teyra_ui_native.dll"
cd "$test_dir"
x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror ui.c -luser32 -lgdi32 -o ui.exe
x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror peer.c -luser32 -lgdi32 -o peer.exe
# Wine 8 lacks bcryptprimitives.dll; newer implementations may use their builtin.
x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -shared bcryptprimitives.c -lbcrypt -o bcryptprimitives.dll
python3 test.py
