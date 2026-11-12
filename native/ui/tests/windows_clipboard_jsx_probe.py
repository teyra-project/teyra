"""Run a Veyra JSX clipboard test with process-local fake Win32 clipboard calls.

Run on Windows with a working Veyra/Clang toolchain:
    python windows_clipboard_jsx_probe.py path/to/veyra.exe path/to/veyra_ui_native.dll
Set CC to choose the compiler used for the small C driver. If the Veyra
library needs toolchain runtime DLLs, make them available to the process.
The C driver refuses to start the UI unless clipboard imports are isolated.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

if sys.platform != 'win32':
    raise SystemExit('Run this native UI probe on Windows.')
if len(sys.argv) != 3:
    raise SystemExit('Pass the Veyra compiler and compiled veyra_ui_native.dll.')
compiler, library = (Path(arg).resolve() for arg in sys.argv[1:])
if not compiler.is_file() or not library.is_file():
    raise SystemExit('Compiler or native UI library not found.')
tests = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='veyra-windows-jsx-clipboard-') as temporary:
    folder = Path(temporary)
    for name in ('windows_clipboard_probe.c', 'windows_clipboard_jsx_probe.c'):
        shutil.copy2(tests / name, folder / name)
    shutil.copy2(tests / 'windows_clipboard_jsx_probe.ve', folder / 'app.ve')
    shutil.copy2(library, folder / 'veyra_ui_native.dll')
    env = os.environ.copy()
    env.pop('VEYRA_UI_LIBRARY', None)
    build = subprocess.run([str(compiler), 'build', 'app.ve', '--lib', '--release', '-o', 'app.dll'],
                           cwd=folder, env=env, capture_output=True, text=True, timeout=180)
    if build.returncode:
        raise RuntimeError(f'Veyra compilation failed:\n{build.stdout}\n{build.stderr}')
    cc = os.environ.get('CC', 'clang')
    build = subprocess.run([cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                            str(folder / 'windows_clipboard_jsx_probe.c'), '-luser32', '-lgdi32',
                            '-o', str(folder / 'probe.exe')],
                           cwd=folder, env=env, capture_output=True, text=True, timeout=120)
    if build.returncode:
        raise RuntimeError(f'probe compilation failed:\n{build.stdout}\n{build.stderr}')
    run = subprocess.run([str(folder / 'probe.exe')], cwd=folder, env=env,
                         capture_output=True, text=True, timeout=120)
    if run.returncode or 'VEYRA_WINDOWS_JSX_CLIPBOARD_ISOLATED_OK' not in run.stdout:
        raise RuntimeError(f'probe failed ({run.returncode}):\n{run.stdout}\n{run.stderr}')
    print(run.stdout, end='')
