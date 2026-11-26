# Windows clipboard cross-process probe

On Linux, run `./run.sh /absolute/path/to/teyra_ui_native.dll` with Wine64,
Xvfb, Python 3 and the x86-64 MinGW C compiler installed. The script creates a
private X server, Wine prefix and temporary build directory. It tests the
installed UI DLL with Win32 clipboard APIs and a separate Win32 process; it
never replaces the clipboard functions. It checks UTF-16, CRLF conversion,
invalid input preservation and external clipboard data. Do not run this test
on macOS or without Xvfb: the clipboard must remain isolated from the desktop.

Wine 8 lacks `bcryptprimitives.dll`, which this Windows DLL imports. The test
builds a compatibility DLL delegating only `ProcessPrng` to Wine's BCrypt RNG.
This does not test a physical Windows machine or a real desktop clipboard.
