"""Check that a Wayland UI never accesses the unrelated private X11 clipboard."""
from pathlib import Path
import os
import select
import subprocess
import sys
import tempfile
import time

program = Path(sys.argv[1]).resolve()
read_fd, write_fd = os.pipe()
xserver = subprocess.Popen(['Xvfb', '-displayfd', str(write_fd), '-screen', '0', '640x480x24', '-nolisten', 'tcp'],
                           pass_fds=(write_fd,), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
os.close(write_fd)
owner = compositor = None
try:
    if not select.select([read_fd], [], [], 15)[0]: raise RuntimeError('Xvfb did not start')
    number = os.read(read_fd, 64).decode().strip()
    if not number.isdigit(): raise RuntimeError('invalid Xvfb display')
    with tempfile.TemporaryDirectory(prefix='veyra-wayland-clipboard-') as temporary:
        root = Path(temporary); runtime = root/'runtime'; runtime.mkdir(mode=0o700)
        env = os.environ.copy()
        env.update(DISPLAY=':'+number, XDG_RUNTIME_DIR=str(runtime), WAYLAND_DISPLAY='wayland-veyra', WINIT_UNIX_BACKEND='wayland')
        source = root/'source'; source.write_bytes(b'private-sentinel')
        with source.open('rb') as stream:
            owner = subprocess.Popen(['xclip','-selection','clipboard','-quiet','-i'], env=env, stdin=stream,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        def clipboard():
            result = subprocess.run(['xclip','-selection','clipboard','-o','-target','UTF8_STRING'],
                                    env=env, capture_output=True, timeout=5)
            return result.stdout if result.returncode == 0 else None
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if owner.poll() is not None: raise RuntimeError('private X11 clipboard owner failed')
            if clipboard() == b'private-sentinel': break
            time.sleep(0.05)
        else: raise RuntimeError('private X11 clipboard not ready')
        log = root/'weston.log'
        with log.open('w') as stream:
            compositor = subprocess.Popen(['weston','--backend=headless-backend.so','--socket=wayland-veyra',
                                           '--idle-time=0','--no-config'], env=env, stdout=stream, stderr=stream)
        deadline = time.monotonic() + 20
        while not (runtime/'wayland-veyra').exists():
            if compositor.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError('Weston failed: '+log.read_text(errors='replace'))
            time.sleep(0.05)
        result = subprocess.run([str(program)], env=env, capture_output=True, text=True, timeout=30)
        if result.returncode or 'VEYRA_WAYLAND_CLIPBOARD_GUARD_OK' not in result.stdout:
            raise RuntimeError((result.returncode,result.stdout,result.stderr))
        if clipboard() != b'private-sentinel': raise RuntimeError('Wayland app altered private X11 clipboard')
        print('VEYRA_WAYLAND_DID_NOT_TOUCH_X11_CLIPBOARD_OK')
finally:
    os.close(read_fd)
    for process in (owner, compositor, xserver):
        if process is None: continue
        process.terminate()
        try: process.wait(timeout=5)
        except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
