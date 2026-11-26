"""Exercise the Windows clipboard adapter with process-local fake Win32 calls.

The test refuses to start the UI unless every clipboard import is intercepted;
it does not access the user's system clipboard.

Run on Windows in an environment with Clang and a Windows SDK:
    python native/ui/tests/windows_clipboard_probe.py path/to/teyra_ui_native.dll
Set CC to choose another compatible C compiler.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

if sys.platform != "win32":
    raise SystemExit("Run this native UI probe on Windows.")
if len(sys.argv) != 2:
    raise SystemExit("Pass the path to the compiled teyra_ui_native.dll.")
library = Path(sys.argv[1]).resolve()
if not library.is_file():
    raise SystemExit(f"UI library not found: {library}")
source = Path(__file__).with_suffix(".c")
compiler = os.environ.get("CC", "clang")

with tempfile.TemporaryDirectory(prefix="teyra-windows-ui-probe-") as temporary:
    folder = Path(temporary)
    shutil.copy2(library, folder / "teyra_ui_native.dll")
    executable = folder / "probe.exe"
    build = subprocess.run(
        [compiler, "-std=c11", "-O0", "-Wall", "-Wextra", "-Werror", str(source),
         "-luser32", "-lgdi32", "-o", str(executable)],
        capture_output=True, text=True, timeout=120,
    )
    if build.returncode:
        raise RuntimeError(f"probe compilation failed:\n{build.stdout}\n{build.stderr}")
    run = subprocess.run([str(executable)], cwd=folder, capture_output=True, text=True, timeout=45)
    if run.returncode or "TEYRA_WINDOWS_ISOLATED_CLIPBOARD_OK" not in run.stdout:
        raise RuntimeError(f"probe failed ({run.returncode}):\n{run.stdout}\n{run.stderr}")
    print(run.stdout, end="")
