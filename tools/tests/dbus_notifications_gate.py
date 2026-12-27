"""Exercise Linux notification, progress, location, media and BlueZ adapters on a private session bus.

Pass the Teyra compiler as argv[1]. On Linux use libdbus-1-dev and dbus-run-session.
For a custom build, set DBUS_PREFIX to a libdbus installation. On Darwin set
DYLD_LIBRARY_PATH to its lib/ directory and build libdbus with getpeereid support.
"""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def run_probe(compiler, directory):
    # Route GeoClue and BlueZ to the same private bus, never to system services.
    os.environ['DBUS_SYSTEM_BUS_ADDRESS'] = os.environ['DBUS_SESSION_BUS_ADDRESS']
    with subprocess.Popen([str(directory / 'service')], cwd=directory,
                          text=True, stdout=subprocess.PIPE) as service:
        try:
            if service.stdout.readline().strip() != 'ready':
                raise RuntimeError('D-Bus notification fixture failed to start')
            subprocess.run([compiler, 'test', 'notification_test.te', '--memory-check', '--jobs', '1'],
                           cwd=directory, check=True, timeout=180)
            if service.wait(timeout=10):
                raise RuntimeError('Unexpected D-Bus request sequence')
        finally:
            if service.poll() is None:
                service.terminate()


def main(compiler, directory):
    command = ['dbus-run-session']
    if prefix := os.environ.get('DBUS_PREFIX'):
        root = Path(prefix).resolve()
        flags = [f'-I{root}/include/dbus-1.0', f'-I{root}/lib/dbus-1.0/include',
                 f'-L{root}/lib', f'-Wl,-rpath,{root}/lib', '-ldbus-1']
        command = [str(root / 'bin/dbus-run-session'), f'--dbus-daemon={root}/bin/dbus-daemon',
                   f'--config-file={root}/share/dbus-1/session.conf']
    elif sys.platform == 'linux':
        flags = shlex.split(subprocess.check_output(
            ['pkg-config', '--cflags', '--libs', 'dbus-1'], text=True))
    else:
        raise RuntimeError('Run on Linux, or provide DBUS_PREFIX on macOS')

    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Werror',
                    str(HERE / 'dbus_notifications.c'), *flags, '-o', str(directory / 'service')],
                   check=True, timeout=30)
    dbus = (ROOT / 'native/sdk/linux_dbus.te').read_text(encoding='utf-8')
    if sys.platform == 'darwin':
        dbus = dbus.replace('libdbus-1.so.3', str(root / 'lib/libdbus-1.dylib'))
    (directory / 'dbus.te').write_text(dbus, encoding='utf-8')
    shutil.copyfile(HERE / 'dbus_session.inc', directory / 'session.te')
    library = directory / ('libmpris.dylib' if sys.platform == 'darwin' else 'libmpris.so')
    shared = '-dynamiclib' if sys.platform == 'darwin' else '-shared'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Werror', '-fPIC', shared,
                    str(HERE / 'dbus_media.c'), *flags, '-o', str(library)], check=True, timeout=30)
    checks = (HERE / 'dbus_media.inc').read_text(encoding='utf-8').replace('"mpris-probe"', f'"{library}"')
    (directory / 'media.te').write_text(checks, encoding='utf-8')
    for service in ('notifications', 'location', 'progress', 'nearby', 'media_session'):
        base = 'notifications/native' if service == 'notifications' else f'system/{service}'
        source = (ROOT / 'std' / base / 'linux.te').read_text(encoding='utf-8')
        source = source.replace('"native/linux/DBus"', '"./dbus"')
        if sys.platform == 'darwin':
            source = source.replace('os == "linux"', 'os == "macos"')
            source = source.replace('os != "linux"', 'os != "macos"')
            source = source.replace('libdbus-1.so.3', str(root / 'lib/libdbus-1.dylib'))
        (directory / (service + '.te')).write_text(source, encoding='utf-8')
    shutil.copyfile(HERE / 'dbus_notifications.inc', directory / 'notification_test.te')
    subprocess.run([*command, '--', sys.executable, str(Path(__file__).resolve()),
                    compiler, '--probe', str(directory)], check=True, timeout=220)


if __name__ == '__main__':
    executable = str(Path(sys.argv[1]).resolve(strict=True))
    if len(sys.argv) == 4 and sys.argv[2] == '--probe':
        run_probe(executable, Path(sys.argv[3]))
    else:
        with TemporaryDirectory(prefix='teyra-dbus-') as work:
            main(executable, Path(work))
