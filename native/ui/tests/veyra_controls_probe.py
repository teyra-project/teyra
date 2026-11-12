"""Exercise std/ui scrolling, checkboxes, a custom element and styled text in a real AppKit window."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
compiler = Path(os.environ.get('VEYRA_UI_TEST_COMPILER', root/'bin/veyra-jsx'))
library = Path(os.environ.get('VEYRA_UI_TEST_LIBRARY', root/'native/ui/target/release/libveyra_ui_native.dylib'))
if sys.platform != 'darwin':
    raise SystemExit('This integration probe requires macOS.')
if not compiler.is_file() or not library.is_file():
    raise SystemExit('Build the compiler and native UI service first.')
with tempfile.TemporaryDirectory(prefix='veyra-ui-controls-') as directory:
    folder = Path(directory)
    source, inject, program = folder/'main.ve', folder/'inject.dylib', folder/'program'
    shutil.copy2(root/'native/ui/tests/veyra_controls_probe.ve', source)
    subprocess.run(['clang', '-fobjc-arc', '-fblocks', '-dynamiclib', '-Wall', '-Wextra', '-Werror', '-framework', 'Cocoa', str(root/'native/ui/tests/appkit_inject_controls.m'), '-o', str(inject)], check=True, timeout=60)
    env = os.environ.copy()
    env['VEYRA_UI_LIBRARY'] = str(library)
    env['VEYRA_JSX_MACRO'] = str(source)
    subprocess.run([str(compiler), 'build', str(source), '-o', str(program)], check=True, capture_output=True, text=True, timeout=120, env=env)
    env['DYLD_INSERT_LIBRARIES'] = str(inject)
    result = subprocess.run([str(program)], env=env, capture_output=True, text=True, timeout=45)
    expected = 'true\ntrue\nЭлемент 39;down 10 10;\nпривет\nok\n'
    if result.returncode or result.stdout != expected:
        raise SystemExit(f'unexpected result {result.returncode}: {result.stdout!r} {result.stderr!r}')
print('VEYRA_APPKIT_CONTROLS_OK')
