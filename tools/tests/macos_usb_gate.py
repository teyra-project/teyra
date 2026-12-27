"""Use a fake Objective-C device with the SDK's real USB transfer implementation."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def check(compiler, directory):
    library = directory / 'libusb_probe.dylib'
    subprocess.run(['clang', '-fobjc-arc', '-Wall', '-Werror', '-framework', 'Foundation',
                    '-dynamiclib', str(HERE / 'macos_usb.m'), '-o', str(library)],
                   check=True, timeout=30)
    source = (ROOT / 'std/system/nearby/macos.te').read_text(encoding='utf-8')
    start = source.index('export fn macUsbOpen(')
    begin = source.index('    const classDevice =', start)
    end = source.index('    return Ok(new MacUsbSession', begin)
    # Replace only physical discovery and opening. Parameter validation, the
    # session, actual selector and native calling convention stay unchanged.
    source = (source[:start] +
              f'import native fn fakeUsbDevice(): Pointer from "{library}" as "fakeUsbDevice";\n' +
              source[start:begin] + '    const device = unsafe fakeUsbDevice();\n' + source[end:])
    (directory / 'adapter.te').write_text(source, encoding='utf-8')
    tests = (HERE / 'macos_usb.inc').read_text(encoding='utf-8')
    (directory / 'usb_test.te').write_text(tests.replace('"probe"', f'"{library}"'), encoding='utf-8')
    subprocess.run([compiler, 'test', 'usb_test.te', '--memory-check', '--jobs', '1'],
                   cwd=directory, check=True, timeout=150)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='teyra-usb-') as folder:
        check(Path(sys.argv[1]).resolve(), Path(folder).resolve())
