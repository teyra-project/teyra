"""Exercise WinRT strings, async, notifications, location and Bluetooth against a macOS ABI fixture."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def check(compiler, directory):
    bridge = directory / 'libwinrt_fixture.dylib'
    subprocess.run(['clang', '-std=c11', '-Wall', '-Werror', '-dynamiclib',
                    str(HERE / 'winrt_adapter.c'), '-o', str(bridge)], check=True, timeout=30)
    module = (ROOT / 'std/interop/winrt.te').read_text(encoding='utf-8')
    test = (ROOT / 'tests/interop_winrt_async_test.te').read_text(encoding='utf-8')
    test += '\n' + (HERE / 'winrt_adapter.inc').read_text(encoding='utf-8')
    test += '\n' + (HERE / 'winrt_nearby.inc').read_text(encoding='utf-8')
    test = test.replace('"../std/interop/winrt"', '"./winrt"').replace('"../std/', '"std/')
    module = module.replace('import { monotonicNanos } from "std/time";',
                            'import native fn testClock(): u64 from "provider" as "clockNanos";\n'
                            'fn monotonicNanos(): u64 => unsafe testClock();')
    if 'fn testClock()' not in module:
        raise RuntimeError('WinRT clock fixture is missing')
    toast = (ROOT / 'std/notifications/native/windows.te').read_text(encoding='utf-8')
    iids = (ROOT / 'std/system/winmd/iids.te').read_text(encoding='utf-8')
    location = (ROOT / 'std/system/location/windows.te').read_text(encoding='utf-8')
    nearby = (ROOT / 'std/system/nearby/windows.te').read_text(encoding='utf-8')
    for name, source in (('winrt.te', module), ('toast.te', toast), ('iids.te', iids),
                         ('location.te', location), ('nearby.te', nearby), ('winrt_test.te', test)):
        source = source.replace('from "std/system/winmd/iids"', 'from "./iids"')
        source = source.replace('from "std/interop/winrt"', 'from "./winrt"')
        source = source.replace('@cfg(os != "windows")', '@cfg(os != "macos")')
        source = source.replace('@cfg(os == "windows")', '@cfg(os == "macos")')
        for library in ('combase.dll', 'kernel32', 'kernel32.dll', 'shell32.dll', 'hid.dll',
                        'setupapi.dll', 'winusb.dll', 'provider'):
            source = source.replace(f'from "{library}"', f'from "{bridge}"')
        (directory / name).write_text(source, encoding='utf-8')
    subprocess.run([compiler, 'test', 'winrt_test.te', '--memory-check', '--jobs', '1'],
                   cwd=directory, check=True, timeout=180)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='teyra-winrt-') as root:
        check(Path(sys.argv[1]).resolve(), Path(root).resolve())
