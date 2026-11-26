#!/usr/bin/env python3
"""Drive the Windows Teyra row in private Wine and Xvfb."""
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
server = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1280x720x24", "-nolisten", "tcp"], pass_fds=(write_fd,), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
os.close(write_fd)
child = None
try:
    if not select.select([read_fd], [], [], 15)[0]:
        raise RuntimeError("Xvfb did not provide a display")
    display_number = os.read(read_fd, 64).decode().strip()
    if not display_number.isdigit():
        raise RuntimeError("Xvfb returned an invalid display")
    env = os.environ.copy()
    env.pop("TEYRA_UI_LIBRARY", None)
    env.update(DISPLAY=":" + display_number, WINIT_UNIX_BACKEND="x11", WINIT_X11_SCALE_FACTOR="1")
    with tempfile.TemporaryDirectory(prefix="teyra-wine-justify-") as temp:
        env.update(WINEPREFIX=str(Path(temp)/"wine-prefix"), WINEARCH="win64", WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=")
        try:
            output = Path(temp) / "stdout"
            errors = Path(temp) / "stderr"
            with output.open("w") as stdout, errors.open("w") as stderr:
                child = subprocess.Popen([os.environ.get("TEYRA_WINE", "/usr/lib/wine/wine64"), str(program)], env=env, stdout=stdout, stderr=stderr)
            deadline = time.monotonic() + 30
            window = None
            while time.monotonic() < deadline:
                if child.poll() is not None:
                    raise RuntimeError("window exited early: " + errors.read_text(errors="replace"))
                found = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^Teyra row layout$"], env=env, text=True, capture_output=True)
                if found.returncode == 0 and found.stdout.strip():
                    window = int(found.stdout.split()[0]); break
                time.sleep(0.05)
            if window is None:
                raise RuntimeError("Teyra button window did not open")
            # Wait for an actual rendered frame, not merely a mapped window.
            x = ctypes.CDLL("libX11.so.6")
            x.XOpenDisplay.argtypes = [ctypes.c_char_p]; x.XOpenDisplay.restype = ctypes.c_void_p
            x.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]; x.XGetImage.restype = ctypes.c_void_p
            x.XGetPixel.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]; x.XGetPixel.restype = ctypes.c_ulong
            x.XDestroyImage.argtypes = [ctypes.c_void_p]; x.XCloseDisplay.argtypes = [ctypes.c_void_p]
            display = x.XOpenDisplay(env["DISPLAY"].encode())
            if not display: raise RuntimeError("cannot connect to Xvfb")
            try:
                rendered = False
                deadline = time.monotonic() + 20
                while time.monotonic() < deadline:
                    image = x.XGetImage(display, window, 10, 10, 1, 1, ctypes.c_ulong(-1).value, 2)
                    if image:
                        pixel = x.XGetPixel(image, 0, 0) & 0xffffff
                        x.XDestroyImage(image)
                        if pixel == 0x101521:
                            rendered = True; break
                    if child.poll() is not None: raise RuntimeError("Teyra window exited before its first frame")
                    time.sleep(0.05)
                if not rendered: raise RuntimeError("Teyra window did not render its first frame")
            finally:
                x.XCloseDisplay(display)
            time.sleep(0.1)
            subprocess.run(["xdotool", "windowfocus", str(window)], env=env, check=True, timeout=5)
            subprocess.run(["xdotool", "mousemove", "--window", str(window), "170", "70", "click", "1"], env=env, check=True, timeout=5)
            status = child.wait(timeout=20)
            actual = output.read_text(errors="replace").replace("\r\n", "\n")
            if status or actual != "1\ntrue\n":
                raise RuntimeError(f"Teyra button failed ({status}): {actual!r}\n" + errors.read_text(errors="replace"))
            print("TEYRA_WINDOWS_WINE_HEIGHT_POINTER_OK")
        finally:
            if child is not None and child.poll() is None:
                child.kill(); child.wait(timeout=5)
            subprocess.run([os.environ.get("TEYRA_WINESERVER", "/usr/lib/wine/wineserver"), "-k"], env=env, capture_output=True, timeout=20)
finally:
    os.close(read_fd)
    if child is not None and child.poll() is None:
        child.kill(); child.wait(timeout=5)
    server.terminate()
    try: server.wait(timeout=5)
    except subprocess.TimeoutExpired: server.kill(); server.wait(timeout=5)
