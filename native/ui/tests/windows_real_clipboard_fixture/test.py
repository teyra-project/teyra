"""Test actual Win32 clipboard calls in a private Xvfb/Wine environment."""
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

if sys.platform != 'linux':
    raise RuntimeError('run this probe on Linux with a private Xvfb display')

root = Path(__file__).resolve().parent
r, w = os.pipe()
xserver = subprocess.Popen(['Xvfb', '-displayfd', str(w), '-screen', '0', '640x480x24', '-nolisten', 'tcp'],
                           pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
os.close(w)
ui = owner = None
try:
    if not select.select([r], [], [], 30)[0]:
        raise RuntimeError('private Xvfb did not start')
    number = os.read(r, 64).decode().strip()
    if not number.isdigit():
        raise RuntimeError('invalid Xvfb display')
    with tempfile.TemporaryDirectory(prefix='teyra-wine-clipboard-') as directory:
        env = os.environ.copy()
        env.update(DISPLAY=':' + number, WINEPREFIX=str(Path(directory)/'prefix'), WINEARCH='win64',
                   WINEDEBUG='-all', WINEDLLOVERRIDES='mscoree,mshtml=')
        env.pop('WAYLAND_DISPLAY', None)
        env.pop('WAYLAND_SOCKET', None)
        def run(*args):
            result = subprocess.run(['wine', *args], cwd=root, env=env, capture_output=True, text=True, timeout=90)
            if result.returncode:
                raise RuntimeError((args, result.returncode, result.stdout, result.stderr[-4000:]))
            return result.stdout
        def wait_line(process, marker):
            deadline = time.monotonic()+120
            seen = []
            while time.monotonic()<deadline:
                if select.select([process.stdout], [], [], 0.1)[0]:
                    line = process.stdout.readline()
                    if line:
                        seen.append(line)
                        if marker in line:
                            return
                if process.poll() is not None:
                    raise RuntimeError((marker, process.returncode, seen, process.stderr.read()[-4000:]))
            raise RuntimeError(('timeout', marker, seen))
        try:
            ui = subprocess.Popen(['wine', 'ui.exe'], cwd=root, env=env, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, text=True, bufsize=1)
            wait_line(ui, 'TEYRA_WIN_REAL_UI_READY')
            if 'PEER_TRIGGER_OK' not in run('peer.exe', 'trigger'):
                raise RuntimeError('peer did not trigger the first input event')
            wait_line(ui, 'TEYRA_WIN_REAL_COPY_OK')
            if 'TEYRA_WIN_PEER_RECEIVED_CRLF_UTF16_OK' not in run('peer.exe', 'read'):
                raise RuntimeError('peer did not read the Teyra clipboard contents')
            print('TEYRA_WIN_INDEPENDENT_PEER_READ_OK', flush=True)
            owner = subprocess.Popen(['wine', 'peer.exe', 'write'], cwd=root, env=env,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
            wait_line(owner, 'TEYRA_WIN_PEER_EXTERNAL_OWNER_READY')
            if 'PEER_TRIGGER_OK' not in run('peer.exe', 'trigger'):
                raise RuntimeError('peer did not trigger the second input event')
            wait_line(ui, 'TEYRA_WIN_REAL_EXTERNAL_PASTE_OK')
            if ui.wait(timeout=60) != 0:
                raise RuntimeError(('UI exited with error', ui.returncode, ui.stderr.read()[-4000:]))
            print('TEYRA_WIN_REAL_WINE_CROSS_PROCESS_CLIPBOARD_OK', flush=True)
        finally:
            for process in (owner, ui):
                if process is not None and process.poll() is None:
                    process.terminate()
                    try: process.wait(timeout=5)
                    except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
            subprocess.run(['wineserver', '-k'], env=env, capture_output=True, timeout=30)
            subprocess.run(['wineserver', '-w'], env=env, capture_output=True, timeout=30)
finally:
    os.close(r)
    xserver.terminate()
    try: xserver.wait(timeout=5)
    except subprocess.TimeoutExpired: xserver.kill(); xserver.wait(timeout=5)
