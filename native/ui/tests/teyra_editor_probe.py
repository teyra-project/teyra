"""Exercise the tests/fixtures/native_ui/contour code editor in a real AppKit window with a private pasteboard."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
compiler = Path(os.environ.get('TEYRA_UI_TEST_COMPILER', root/'bin/teyra-jsx'))
library = Path(os.environ.get('TEYRA_UI_TEST_LIBRARY', root/'native/ui/target/release/libteyra_ui_native.dylib'))
if sys.platform != 'darwin':
    raise SystemExit('This integration probe requires macOS.')
if not compiler.is_file() or not library.is_file():
    raise SystemExit('Build the compiler and native UI service first.')
with tempfile.TemporaryDirectory(prefix='teyra-ui-editor-') as directory:
    folder = Path(directory)
    source, inject, program = folder/'main.te', folder/'inject.dylib', folder/'program'
    shutil.copy2(root/'native/ui/tests/teyra_editor_probe.te', source)
    shutil.copytree(root/'tests/fixtures/native_ui/contour/editor', folder/'editor')
    subprocess.run(['clang', '-fobjc-arc', '-fblocks', '-dynamiclib', '-Wall', '-Wextra', '-Werror', '-framework', 'Cocoa', str(root/'native/ui/tests/appkit_inject_editor.m'), '-o', str(inject)], check=True, timeout=60)
    env = os.environ.copy()
    env['TEYRA_UI_LIBRARY'] = str(library)
    env['TEYRA_JSX_MACRO'] = str(source)
    subprocess.run([str(compiler), 'build', str(source), '-o', str(program)], check=True, capture_output=True, text=True, timeout=120, env=env)
    env['DYLD_INSERT_LIBRARIES'] = str(inject)
    result = subprocess.run([str(program)], env=env, capture_output=True, text=True, timeout=45)
    expected = '// Пример да\nabcbc   z\nfunction sum(values: number[]): number {\n    return values.length;\n}\n\nok\n'
    if result.returncode or result.stdout != expected:
        raise SystemExit(f'unexpected result {result.returncode}: {result.stdout!r} {result.stderr!r}')
print('TEYRA_APPKIT_EDITOR_OK')
