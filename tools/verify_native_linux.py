"""Build and execute a representative native Veyra corpus on Linux x86-64.

Usage: python3 tools/verify_native_linux.py path/to/veyra
Set VEYRA_CLANG when Clang is not on PATH. All generated files are temporary.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
examples = Path(__file__).resolve().parent.parent / 'examples'
env = os.environ.copy()
version = subprocess.run([str(compiler), '--version'], env=env, capture_output=True, text=True, timeout=30)
assert version.returncode == 0 and version.stdout.startswith('veyra '), version
cases = {
    'hello': 'Hello from Veyra 👋\n42\n2.5\n2\n',
    'references': 'Veyra\n41\nStatic ownership\n42\n',
    'async': 'worker\nworker\n42\n',
    'overloads': 'number\ntext\nother\n41\n42\n',
    'target-cfg': 'other supported target\nx86-64\n',
}
with tempfile.TemporaryDirectory(prefix='veyra-linux-x86-') as directory:
    root = Path(directory)
    def run_case(item):
        name, expected = item
        case = root / name
        case.mkdir()
        source = case / 'main.ve'
        source.write_bytes((examples / (name + '.ve')).read_bytes())
        output = case / 'app'
        build = subprocess.run([str(compiler), 'build', str(source), '--release', '-o', str(output)],
                               env=env, capture_output=True, text=True, timeout=180)
        assert build.returncode == 0, (name, build.stdout, build.stderr)
        assert not (case / 'libveyra_ui_native.so').exists(), (name, 'unused UI service was copied')
        program = subprocess.run([str(output)], env=env, capture_output=True, text=True, timeout=30)
        assert program.returncode == 0 and program.stdout == expected, (name, program.stdout, program.stderr)
        return name
    with ThreadPoolExecutor(max_workers=2) as pool:
        for name in pool.map(run_case, cases.items()):
            print('VEYRA_X86_EXAMPLE_OK', name, flush=True)
    invalid = root / 'moved.ve'
    invalid.write_text('import {print} from "std/io"; fn consume(value:&move string) {} '
                       'fn main(){let value="x"; consume(value); print(value);}')
    checked = subprocess.run([str(compiler), 'check', str(invalid)], env=env,
                             capture_output=True, text=True, timeout=60)
    assert checked.returncode != 0 and 'mov' in checked.stderr.lower(), (checked.stdout, checked.stderr)
    print('VEYRA_X86_OWNERSHIP_REJECTION_OK', flush=True)
print('VEYRA_X86_NATIVE_CORPUS_OK', flush=True)
