"""Test an installed Windows UI service with a Veyra JSX/reactivity program.

Run on Windows: python windows_jsx_probe.py path/to/veyra.exe path/to/veyra_ui_native.dll
The probe only sends events to the child process it starts. CC defaults to clang.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

if sys.platform != "win32" or len(sys.argv) != 3:
    raise SystemExit("Run on Windows with paths to veyra.exe and veyra_ui_native.dll.")
compiler, library = (Path(value).resolve() for value in sys.argv[1:])
if not compiler.is_file() or not library.is_file():
    raise SystemExit("The compiler and UI DLL must exist.")
here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="veyra-windows-jsx-") as temporary:
    root = Path(temporary)
    shutil.copy2(here / "veyra_button_probe.ve", root / "main.ve")
    build_env = os.environ.copy()
    build_env["VEYRA_UI_LIBRARY"] = str(library)
    build = subprocess.run([str(compiler), "build", "main.ve", "--release", "-o", "app.exe"],
                           cwd=root, env=build_env, text=True, capture_output=True, timeout=180)
    if build.returncode or not (root / "veyra_ui_native.dll").is_file():
        raise RuntimeError(f"Veyra build or UI packaging failed ({build.returncode}):\n{build.stdout}\n{build.stderr}")
    cc = os.environ.get("CC", "clang")
    build = subprocess.run([cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            str(here / "windows_jsx_probe.c"), "-luser32", "-lgdi32", "-o", str(root / "probe.exe")],
                           cwd=root, text=True, capture_output=True, timeout=120)
    if build.returncode:
        raise RuntimeError(f"Probe compilation failed ({build.returncode}):\n{build.stdout}\n{build.stderr}")
    run_env = os.environ.copy()
    run_env.pop("VEYRA_UI_LIBRARY", None)
    result = subprocess.run([str(root / "probe.exe")], cwd=root, env=run_env,
                            text=True, capture_output=True, timeout=90)
    output = (root / "app.stdout").read_text(errors="replace") if (root / "app.stdout").is_file() else ""
    errors = (root / "app.stderr").read_text(errors="replace") if (root / "app.stderr").is_file() else ""
    if result.returncode or "VEYRA_WINDOWS_JSX_PROBE_OK" not in result.stdout or output.replace("\r\n", "\n") != "1\ntrue\n":
        raise RuntimeError(f"JSX probe failed ({result.returncode}):\n{result.stdout}\n{result.stderr}\n{output}\n{errors}")
    print(result.stdout, end="")
    print("VEYRA_WINDOWS_JSX_REACTIVITY_OK")
