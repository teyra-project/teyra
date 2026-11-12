#!/usr/bin/env python3
"""Test Veyra JSX cut/paste/undo using only a private Xvfb clipboard."""
import ctypes
import os
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path

program = Path(sys.argv[1]).resolve()
read_fd, write_fd = os.pipe()
server = subprocess.Popen(['Xvfb', '-displayfd', str(write_fd), '-screen', '0', '1280x720x24', '-nolisten', 'tcp'],
                          pass_fds=(write_fd,), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
os.close(write_fd)
child = None
manager = None
try:
    if not select.select([read_fd], [], [], 15)[0]:
        raise RuntimeError('Xvfb did not provide a display')
    display_number = os.read(read_fd, 64).decode().strip()
    if not display_number.isdigit():
        raise RuntimeError('invalid Xvfb display')
    env = os.environ.copy()
    env.pop('VEYRA_UI_LIBRARY', None)
    env.update(DISPLAY=':' + display_number, WINIT_UNIX_BACKEND='x11', WINIT_X11_SCALE_FACTOR='1')
    manager_path = env.get('VEYRA_X11_TEST_MANAGER')
    if manager_path:
        manager = subprocess.Popen([manager_path, 'save'], env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, bufsize=0)
        if not select.select([manager.stdout], [], [], 15)[0] or manager.stdout.readline() != b'READY\n':
            raise RuntimeError('test clipboard manager did not start')
    with tempfile.TemporaryDirectory(prefix='veyra-linux-clipboard-') as temp:
        output = Path(temp) / 'stdout'
        errors = Path(temp) / 'stderr'
        with output.open('w') as stdout, errors.open('w') as stderr:
            child = subprocess.Popen([str(program)], env=env, stdout=stdout, stderr=stderr)
        deadline = time.monotonic() + 30
        window = None
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise RuntimeError('window exited early: ' + errors.read_text(errors='replace'))
            found = subprocess.run(['xdotool', 'search', '--onlyvisible', '--name', '^Veyra Linux clipboard$'],
                                   env=env, text=True, capture_output=True)
            if found.returncode == 0 and found.stdout.strip():
                window = int(found.stdout.split()[0]); break
            time.sleep(0.05)
        if window is None: raise RuntimeError('window did not open')
        x = ctypes.CDLL('libX11.so.6')
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]; x.XOpenDisplay.restype = ctypes.c_void_p
        x.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]; x.XGetImage.restype = ctypes.c_void_p
        x.XGetPixel.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]; x.XGetPixel.restype = ctypes.c_ulong
        x.XDestroyImage.argtypes = [ctypes.c_void_p]; x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        display = x.XOpenDisplay(env['DISPLAY'].encode())
        if not display: raise RuntimeError('cannot connect to private Xvfb')
        try:
            deadline = time.monotonic() + 20
            rendered = False
            while time.monotonic() < deadline:
                image = x.XGetImage(display, window, 10, 100, 1, 1, ctypes.c_ulong(-1).value, 2)
                if image:
                    pixel = x.XGetPixel(image, 0, 0) & 0xffffff
                    x.XDestroyImage(image)
                    if pixel == 0x101521: rendered = True; break
                if child.poll() is not None: raise RuntimeError('window exited before first frame')
                time.sleep(0.05)
            if not rendered: raise RuntimeError('window did not render')
        finally:
            x.XCloseDisplay(display)
        subprocess.run(['xdotool', 'windowfocus', str(window)], env=env, check=True, timeout=5)
        subprocess.run(['xdotool', 'mousemove', '--window', str(window), '250', '20', 'click', '1'], env=env, check=True, timeout=5)
        subprocess.run(['xdotool', 'key', '--clearmodifiers', 'ctrl+a', 'ctrl+x'], env=env, check=True, timeout=5)
        def wait_marker(marker):
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                if marker in output.read_text(errors='replace'): return
                if child.poll() is not None: raise RuntimeError('app exited: ' + errors.read_text(errors='replace'))
                time.sleep(0.05)
            raise RuntimeError('timed out waiting for ' + marker + ': ' + errors.read_text(errors='replace'))
        wait_marker('CUT\n')
        copied = subprocess.run(['xclip', '-selection', 'clipboard', '-o', '-target', 'UTF8_STRING'],
                                env=env, capture_output=True, timeout=10)
        if copied.returncode or copied.stdout != 'a😀b'.encode():
            raise RuntimeError(('clipboard mismatch', copied.returncode, copied.stdout, copied.stderr))
        subprocess.run(['xdotool', 'key', '--clearmodifiers', 'ctrl+v'], env=env, check=True, timeout=5)
        wait_marker('PASTE\n')
        # Send WM_DELETE_WINDOW rather than destroying the X window underneath Winit.
        class ClientData(ctypes.Union):
            _fields_ = [('bytes', ctypes.c_char * 20), ('shorts', ctypes.c_short * 10), ('longs', ctypes.c_long * 5)]
        class ClientMessage(ctypes.Structure):
            _fields_ = [('type', ctypes.c_int), ('serial', ctypes.c_ulong), ('send_event', ctypes.c_int),
                        ('display', ctypes.c_void_p), ('window', ctypes.c_ulong), ('message_type', ctypes.c_ulong),
                        ('format', ctypes.c_int), ('data', ClientData)]
        class XEvent(ctypes.Union):
            _fields_ = [('client', ClientMessage), ('pad', ctypes.c_long * 24)]
        x.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]; x.XInternAtom.restype = ctypes.c_ulong
        x.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.POINTER(XEvent)]
        x.XSendEvent.restype = ctypes.c_int
        x.XFlush.argtypes = [ctypes.c_void_p]
        display = x.XOpenDisplay(env['DISPLAY'].encode())
        if not display: raise RuntimeError('cannot reconnect to private Xvfb')
        try:
            event = XEvent()
            event.client.type = 33
            event.client.display = display
            event.client.window = window
            event.client.message_type = x.XInternAtom(display, b'WM_PROTOCOLS', 0)
            event.client.format = 32
            event.client.data.longs[0] = x.XInternAtom(display, b'WM_DELETE_WINDOW', 0)
            event.client.data.longs[1] = 0
            if not x.XSendEvent(display, window, 0, 0, ctypes.byref(event)):
                raise RuntimeError('cannot send WM_DELETE_WINDOW')
            x.XFlush(display)
        finally:
            x.XCloseDisplay(display)
        status = child.wait(timeout=20)
        actual = output.read_text(errors='replace').replace('\r\n', '\n')
        if status or actual != 'CUT\nPASTE\ntrue\n':
            raise RuntimeError(f'clipboard JSX failed ({status}): {actual!r}\n' + errors.read_text(errors='replace'))
        print('VEYRA_LINUX_JSX_CLIPBOARD_OK')
        if manager is not None:
            for expected in (b'REQUEST\n', b'SAVED 6\n'):
                if not select.select([manager.stdout], [], [], 15)[0] or manager.stdout.readline() != expected:
                    raise RuntimeError('clipboard manager did not save the JSX selection')
            copied = subprocess.run(['xclip', '-selection', 'clipboard', '-o', '-target', 'UTF8_STRING'],
                                    env=env, capture_output=True, timeout=10)
            if copied.returncode or copied.stdout != 'a😀b'.encode():
                raise RuntimeError(('clipboard not retained after JSX exit', copied.returncode, copied.stderr))
            print('VEYRA_LINUX_JSX_CLIPBOARD_SAVED_OK')
finally:
    os.close(read_fd)
    if child is not None and child.poll() is None:
        child.kill(); child.wait(timeout=5)
    if manager is not None and manager.poll() is None:
        manager.terminate()
        try: manager.wait(timeout=5)
        except subprocess.TimeoutExpired: manager.kill(); manager.wait(timeout=5)
    server.terminate()
    try: server.wait(timeout=5)
    except subprocess.TimeoutExpired: server.kill(); server.wait(timeout=5)
