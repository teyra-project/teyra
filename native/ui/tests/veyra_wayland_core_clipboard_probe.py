#!/usr/bin/env python3
"""Test a real Veyra TextInput on a private, headless Sway compositor.

Run: python3 veyra_wayland_clipboard_probe.py /path/to/compiled/app
The app is built from veyra_linux_clipboard_probe.ve with the UI library next
 to it. Sway, wl-clipboard and wtype are required. No user display is accessed.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

program = Path(sys.argv[1]).resolve()
uid = 65534 if os.geteuid() == 0 else os.geteuid()
gid = 65534 if os.geteuid() == 0 else os.getegid()

def demote():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(gid)
        os.setuid(uid)

def invoke(command, env, **kwargs):
    return subprocess.run(command, env=env, preexec_fn=demote, capture_output=True, timeout=10, **kwargs)

def find_window(node):
    if node.get('name') == 'Veyra Linux clipboard':
        return node
    for child in node.get('nodes', []) + node.get('floating_nodes', []):
        if window := find_window(child):
            return window
    return None

with tempfile.TemporaryDirectory(prefix='veyra-wayland-jsx-') as directory:
    root = Path(directory)
    if os.geteuid() == 0:
        os.chown(root, uid, gid)
    root.chmod(0o700)
    config = root / 'config'
    config.write_text('output * bg #101521 solid_color\ndefault_border none\n')
    if os.geteuid() == 0:
        os.chown(config, uid, gid)
    env = os.environ.copy()
    for name in ('DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'SWAYSOCK',
                 'I3SOCK', 'DBUS_SESSION_BUS_ADDRESS', 'VEYRA_UI_LIBRARY'):
        env.pop(name, None)
    env.update(HOME=str(root), XDG_RUNTIME_DIR=str(root), XDG_CONFIG_HOME=str(root),
               WLR_BACKENDS='headless', WLR_RENDERER='pixman', WLR_LIBINPUT_NO_DEVICES='1',
               WINIT_UNIX_BACKEND='wayland')
    log = root / 'sway.log'
    with log.open('w') as output:
        compositor = subprocess.Popen(['sway', '--unsupported-gpu', '--config', str(config)],
                                      env=env, preexec_fn=demote, stdout=output, stderr=output)
    child = None
    try:
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if compositor.poll() is not None:
                raise RuntimeError('compositor exited: ' + log.read_text(errors='replace'))
            wayland = [path for path in root.glob('wayland-*') if path.is_socket()]
            sockets = [path for path in root.glob('sway-ipc.*.sock') if path.is_socket()]
            if wayland and sockets:
                env.update(WAYLAND_DISPLAY=wayland[0].name, SWAYSOCK=str(sockets[0]))
                break
            time.sleep(0.05)
        else:
            raise RuntimeError('no private Sway socket: ' + log.read_text(errors='replace'))
        output, errors = root / 'stdout', root / 'stderr'
        launcher = env.get('VEYRA_SECURITY_LAUNCHER')
        command = [launcher, str(program)] if launcher else [str(program)]
        with output.open('w') as stdout, errors.open('w') as stderr:
            child = subprocess.Popen(command, env=env, preexec_fn=demote,
                                     stdout=stdout, stderr=stderr)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise RuntimeError('window exited early: ' + errors.read_text(errors='replace'))
            result = invoke(['swaymsg', '-r', '-t', 'get_tree'], env)
            if result.returncode == 0:
                window = find_window(json.loads(result.stdout))
                if window and window.get('pid') == child.pid:
                    break
            time.sleep(0.05)
        else:
            raise RuntimeError('window did not open: ' + errors.read_text(errors='replace'))
        # Give the first frame and winit's input handlers time to become available.
        time.sleep(0.5)
        rect = window['rect']
        x = rect['x'] + min(250, max(10, rect['width'] - 10))
        y = rect['y'] + 20
        for command in (f'seat seat0 cursor set {x} {y}',
                        'seat seat0 cursor press button1', 'seat seat0 cursor release button1'):
            result = invoke(['swaymsg', '-r', command], env)
            if result.returncode or not all(item.get('success') for item in json.loads(result.stdout)):
                raise RuntimeError(('failed to send pointer event', command, result.stdout, result.stderr))
        def keys(*args):
            # Let winit bind the newly announced virtual keyboard before sending keys.
            result = invoke(['wtype', '-s', '500', *args, '-s', '100'], env)
            if result.returncode:
                raise RuntimeError(('wtype failed', result.stdout, result.stderr))
        def wait_marker(marker):
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                if marker in output.read_text(errors='replace'):
                    return
                if child.poll() is not None:
                    raise RuntimeError('app exited: ' + errors.read_text(errors='replace'))
                time.sleep(0.05)
            raise RuntimeError('timed out waiting for ' + marker + ': ' + errors.read_text(errors='replace'))
        keys('-k', 'Tab')
        time.sleep(0.2)
        keys('-M', 'ctrl', '-k', 'a', '-k', 'x', '-m', 'ctrl')
        wait_marker('CUT\n')
        result = invoke(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'], env)
        if result.returncode or result.stdout != 'a😀b'.encode():
            raise RuntimeError(('clipboard mismatch', result.returncode, result.stdout, result.stderr))
        keys('-M', 'ctrl', '-k', 'v', '-m', 'ctrl')
        wait_marker('PASTE\n')
        result = invoke(['swaymsg', '-r', f'[con_id={window["id"]}] kill'], env)
        if result.returncode or not all(item.get('success') for item in json.loads(result.stdout)):
            raise RuntimeError(('cannot close window', result.stdout, result.stderr))
        status = child.wait(timeout=20)
        actual = output.read_text(errors='replace').replace('\r\n', '\n')
        if launcher:
            assert 'CORE_PRIVILEGED_GLOBALS_HIDDEN_OK\n' in actual, actual
            actual = actual.replace('CORE_PRIVILEGED_GLOBALS_HIDDEN_OK\n', '')
        if status or actual != 'CUT\nPASTE\ntrue\n':
            raise RuntimeError(f'clipboard JSX failed ({status}): {actual!r}\n' + errors.read_text(errors='replace'))
        if launcher: print('VEYRA_WAYLAND_CORE_SANDBOX_JSX_OK', flush=True)
        print('VEYRA_WAYLAND_JSX_CLIPBOARD_OK', flush=True)
    finally:
        if child is not None and child.poll() is None:
            child.kill()
            child.wait(timeout=5)
        compositor.terminate()
        try:
            compositor.wait(timeout=5)
        except subprocess.TimeoutExpired:
            compositor.kill()
            compositor.wait(timeout=5)
