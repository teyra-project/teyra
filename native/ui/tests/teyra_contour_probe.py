"""Drive the tests/fixtures/native_ui/contour shell in a real AppKit window on a temporary project."""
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
with tempfile.TemporaryDirectory(prefix='teyra-ui-contour-') as directory:
    folder = Path(directory)
    app = folder/'app'
    shutil.copytree(root/'tests/fixtures/native_ui/contour', app, ignore=shutil.ignore_patterns('dist', '.teyra', '*.dSYM'))
    project = folder/'project'
    (project/'src').mkdir(parents=True)
    (project/'node_modules').mkdir()
    (project/'src'/'main.ts').write_text('export const x = 1;\n', encoding='utf-8')
    (project/'README.md').write_text('# Проект\n', encoding='utf-8')
    # A repository with one commit; the edit below shows up in the Git section.
    git = ['git', '-c', 'user.email=probe@example.invalid', '-c', 'user.name=probe']
    subprocess.run(['git', 'init', '-q', '-b', 'main', str(project)], check=True, timeout=30)
    subprocess.run(git + ['-C', str(project), 'add', 'src/main.ts', 'README.md'], check=True, timeout=30)
    subprocess.run(git + ['-C', str(project), 'commit', '-q', '-m', 'Первый коммит'], check=True, timeout=30)
    inject, program = folder/'inject.dylib', folder/'program'
    subprocess.run(['clang', '-fobjc-arc', '-fblocks', '-dynamiclib', '-Wall', '-Wextra', '-Werror', '-framework', 'Cocoa', str(root/'native/ui/tests/appkit_inject_contour.m'), '-o', str(inject)], check=True, timeout=60)
    env = os.environ.copy()
    env['TEYRA_UI_LIBRARY'] = str(library)
    # The Teyra JSX driver selects the app's macro declaration by its exact path.
    env['TEYRA_JSX_MACRO'] = str(app/'jsx.te')
    subprocess.run([str(compiler), 'build', str(app/'main.te'), '-o', str(program)], check=True, capture_output=True, text=True, timeout=180, env=env)
    env['DYLD_INSERT_LIBRARIES'] = str(inject)
    # An unreachable server keeps the probe away from a real «Контур» server.
    result = subprocess.run([str(program), str(project), 'http://127.0.0.1:1'], env=env, capture_output=True, text=True, timeout=60)
    saved = (project/'src'/'main.ts').read_text(encoding='utf-8')
    if result.returncode or saved != 'export const x = 1; // edit\n':
        raise SystemExit(f'unexpected result {result.returncode}: {saved!r} {result.stdout!r} {result.stderr!r}')
print('TEYRA_APPKIT_CONTOUR_OK')
