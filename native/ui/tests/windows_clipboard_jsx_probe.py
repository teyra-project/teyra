"""Run a Teyra JSX clipboard test with process-local fake Win32 clipboard calls.

Run on Windows with a working Teyra/Clang toolchain:
    python windows_clipboard_jsx_probe.py path/to/teyra.exe path/to/teyra_ui_native.dll
Set CC to choose the compiler used for the small C driver. If the Teyra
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
    raise SystemExit('Pass the Teyra compiler and compiled teyra_ui_native.dll.')
compiler, library = (Path(arg).resolve() for arg in sys.argv[1:])
if not compiler.is_file() or not library.is_file():
    raise SystemExit('Compiler or native UI library not found.')
tests = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='teyra-windows-jsx-clipboard-') as temporary:
    folder = Path(temporary)
    for name in ('windows_clipboard_probe.c', 'windows_clipboard_jsx_probe.c'):
        shutil.copy2(tests / name, folder / name)
    shutil.copy2(tests / 'windows_clipboard_jsx_probe.te', folder / 'app.te')
    shutil.copy2(library, folder / 'teyra_ui_native.dll')
    env = os.environ.copy()
    env.pop('TEYRA_UI_LIBRARY', None)
    build = subprocess.run([str(compiler), 'build', 'app.te', '--lib', '--release', '-o', 'app.dll'],
                           cwd=folder, env=env, capture_output=True, text=True, timeout=180)
    if build.returncode:
        raise RuntimeError(f'Teyra compilation failed:\n{build.stdout}\n{build.stderr}')
    cc = os.environ.get('CC', 'clang')
    build = subprocess.run([cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                            str(folder / 'windows_clipboard_jsx_probe.c'), '-luser32', '-lgdi32',
                            '-o', str(folder / 'probe.exe')],
                           cwd=folder, env=env, capture_output=True, text=True, timeout=120)
    if build.returncode:
        raise RuntimeError(f'probe compilation failed:\n{build.stdout}\n{build.stderr}')
    run = subprocess.run([str(folder / 'probe.exe')], cwd=folder, env=env,
                         capture_output=True, text=True, timeout=120)
    if run.returncode or 'TEYRA_WINDOWS_JSX_CLIPBOARD_ISOLATED_OK' not in run.stdout:
        raise RuntimeError(f'probe failed ({run.returncode}):\n{run.stdout}\n{run.stderr}')
    print(run.stdout, end='')
