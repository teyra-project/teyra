"""Check SDK package reuse, corruption fallback, and parallel diagnostics."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory


PROGRAM = '''import { Map } from "std/maps";
fn main(): int {
    let values = Map<string, string>.make();
    values.set("key", "value");
    const value = values.get("key") ?? "";
    return value == "value" ? 0 : 1;
}
'''


def checked(compiler, entry, environment, *, success=True):
    result = subprocess.run([str(compiler), 'check', str(entry)], cwd=entry.parent,
                            env=environment, capture_output=True, text=True, timeout=240)
    assert (result.returncode == 0) == success, result.stdout + result.stderr
    return result.stderr


def test_package(compiler, root, environment):
    cache = root / 'checked'
    first = root / 'first.te'
    second = root / 'second.te'
    first.write_text(PROGRAM, encoding='utf-8')
    second.write_text('fn value(): string => "value";\n' + PROGRAM.replace('values.set("key", "value")',
                       'values.set("key", value())'), encoding='utf-8')
    environment = {**environment, 'TEYRA_SDK_CACHE': str(cache), 'TEYRA_REFERENCE_JOBS': '1'}
    prepared = checked(compiler, first, {**environment, 'TEYRA_SDK_PRECOMPUTE': '1'})
    packages = list(cache.glob('*.sdk'))
    assert len(packages) == 1, prepared
    loaded = checked(compiler, second, environment)
    assert re.search(r'SDK cache: [1-9]\d* modules reused', loaded), loaded
    assert re.search(r'SDK cache: [1-9]\d* specialized bodies reused', loaded), loaded
    artifact = packages[0]
    content = artifact.read_bytes()
    artifact.write_bytes(bytes([content[0] ^ 1]) + content[1:])
    fallback = checked(compiler, second, environment)
    assert 'SDK cache: 0 modules reused' in fallback, fallback


def test_workers(compiler, root, environment):
    entry = root / 'leaves.te'
    helpers = []
    # Two distinct worker jobs plus one equivalent body at another span.
    for name, width in (('first', 440), ('second', 441), ('third', 440)):
        helpers.append(f'fn {name}(owner: &int): int {{\n'
                       '    const view = &owner;\n    let sum = 0;\n'
                       + '    sum += view;\n' * width + '    return sum;\n}\n')
    entry.write_text(''.join(helpers) + 'fn main(): int => 0;\n', encoding='utf-8')
    temp = root / 'reference-packets'
    temp.mkdir()
    marker = temp / 'unrelated'
    marker.write_text('keep', encoding='utf-8')
    environment = {**environment, 'TEYRA_SDK_CACHE': 'off', 'TMPDIR': str(temp), 'TEMP': str(temp), 'TMP': str(temp)}

    def assert_clean():
        leftovers = list(temp.glob('teyra-reference-*'))
        assert not leftovers, leftovers
        assert marker.read_text(encoding='utf-8') == 'keep'

    serial = checked(compiler, entry, {**environment, 'TEYRA_REFERENCE_JOBS': '1'})
    parallel = checked(compiler, entry, environment)
    assert '0 leaves checked by workers' in serial, serial
    assert re.search(r'[1-9]\d* leaves checked by workers', parallel), parallel
    for report in (serial, parallel):
        assert re.search(r'[1-9]\d* identical lea(?:f|ves) reused', report), report
    assert_clean()
    bad = helpers[0].replace('const view = &owner;', 'let local = 1;\n    const view = &local;\n    local = 2;')
    entry.write_text(bad + ''.join(helpers[1:]) + 'fn main(): int => 0;\n', encoding='utf-8')
    serial = checked(compiler, entry, {**environment, 'TEYRA_REFERENCE_JOBS': '1'}, success=False)
    parallel = checked(compiler, entry, environment, success=False)
    assert_clean()
    assert [line for line in serial.splitlines() if line.startswith('error:')] == [
        line for line in parallel.splitlines() if line.startswith('error:')]


def test_incremental_cache_miss(compiler, root, environment):
    if sys.platform not in ('darwin', 'linux'):
        return
    cache = root / 'empty-sdk'
    cache.mkdir()
    gate = Path(__file__).with_name('dev_function_incremental_gate.py')
    result = subprocess.run([sys.executable, '-B', str(gate), str(compiler)],
                            env={**environment, 'TEYRA_SDK_CACHE': str(cache), 'TEYRA_BUILD_PROGRESS': 'plain'},
                            capture_output=True, text=True, timeout=240)
    assert result.returncode == 0, result.stdout + result.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('bundle', type=Path)
    arguments = parser.parse_args()
    environment = {**os.environ, 'TEYRA_STD_BUNDLE': str(arguments.bundle.resolve()),
                   'TEYRA_SDK_CACHE_REPORT': '1', 'NO_COLOR': '1'}
    for key in ('TEYRA_SDK_PRECOMPUTE', 'TEYRA_REFERENCE_JOBS'):
        environment.pop(key, None)
    with TemporaryDirectory(prefix='teyra-sdk-gate-') as directory:
        root = Path(directory)
        test_package(arguments.compiler.resolve(), root, environment)
        test_workers(arguments.compiler.resolve(), root, environment)
        test_incremental_cache_miss(arguments.compiler.resolve(), root, environment)
    print('checked SDK gate passed')


if __name__ == '__main__':
    main()
