#!/usr/bin/env python3
"""Run the compiled software-platform probe on an isolated Xvfb display.

Requires Xvfb, xdotool and libX11. Pass the native probe executable as argv[1].
The X server has no TCP listener and is terminated on all paths.
"""
import ctypes
import os
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path

program = Path(sys.argv[1]).resolve()
# A missing display must produce an actionable error instead of only an ABI code.
invalid_env = os.environ.copy()
invalid_env.update(DISPLAY="veyra-invalid-display", WINIT_UNIX_BACKEND="x11")
failed = subprocess.run([str(program), "--smoke"], env=invalid_env, text=True, capture_output=True, timeout=15)
if failed.returncode == 0 or "Veyra UI: cannot initialize the event loop:" not in failed.stderr:
    raise RuntimeError(f"missing event-loop diagnostic: {failed.stdout}\n{failed.stderr}")
print("VEYRA_LINUX_UI_INIT_FAILURE_OK")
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
    env.update(DISPLAY=":" + display_number, WINIT_UNIX_BACKEND="x11", WINIT_X11_SCALE_FACTOR="1")
    with tempfile.TemporaryDirectory(prefix="veyra-linux-ui-") as temp:
        output = Path(temp) / "stdout"
        errors = Path(temp) / "stderr"
        with output.open("w") as stdout, errors.open("w") as stderr:
            child = subprocess.Popen([str(program)], env=env, stdout=stdout, stderr=stderr)
        deadline = time.monotonic() + 25
        window = None
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise RuntimeError("window exited early: " + errors.read_text(errors="replace"))
            found = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^Veyra Software Probe$"], env=env, text=True, capture_output=True)
            if found.returncode == 0 and found.stdout.strip() and "WINDOW_FRAME_READY" in output.read_text(errors="replace"):
                window = int(found.stdout.split()[0]); break
            time.sleep(0.05)
        if window is None:
            raise RuntimeError("visible window or first frame not found: " + errors.read_text(errors="replace"))
        x = ctypes.CDLL("libX11.so.6")
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]; x.XOpenDisplay.restype = ctypes.c_void_p
        x.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]; x.XGetImage.restype = ctypes.c_void_p
        x.XGetPixel.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]; x.XGetPixel.restype = ctypes.c_ulong
        x.XDestroyImage.argtypes = [ctypes.c_void_p]; x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        display = x.XOpenDisplay(env["DISPLAY"].encode())
        if not display: raise RuntimeError("cannot connect to Xvfb")
        try:
            ok = False
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                image = x.XGetImage(display, window, 0, 0, 160, 100, ctypes.c_ulong(-1).value, 2)
                if image:
                    red = x.XGetPixel(image, 20, 20) & 0xffffff
                    background = x.XGetPixel(image, 80, 20) & 0xffffff
                    text_visible = any((x.XGetPixel(image, px, py) & 0xffffff) != 0x123456
                                       for py in range(65, 96) for px in range(60, 150))
                    x.XDestroyImage(image)
                    if red == 0xff0000 and background == 0x123456 and text_visible:
                        ok = True; break
                time.sleep(0.05)
            if not ok: raise RuntimeError("presented pixels have unexpected colors")
        finally:
            x.XCloseDisplay(display)
        subprocess.run(["xdotool", "windowfocus", str(window)], env=env, check=True, timeout=5)
        subprocess.run(["xdotool", "mousemove", "--window", str(window), "20", "20", "click", "1"], env=env, check=True, timeout=5)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and "SOFTWARE_BUTTON_CLICKED" not in output.read_text(errors="replace"):
            if child.poll() is not None:
                raise RuntimeError("window exited before button activation")
            time.sleep(0.05)
        if "SOFTWARE_BUTTON_CLICKED" not in output.read_text(errors="replace"):
            raise RuntimeError("button click was not delivered")
        subprocess.run(["xdotool", "key", "Escape"], env=env, check=True, timeout=5)
        status = child.wait(timeout=15)
        if status or "SOFTWARE_WINDOW_EVENTS_OK" not in output.read_text(errors="replace"):
            raise RuntimeError(f"window input probe failed ({status}): " + errors.read_text(errors="replace"))
        print("VEYRA_LINUX_SOFTWARE_UI_OK")
finally:
    os.close(read_fd)
    if child is not None and child.poll() is None:
        child.kill(); child.wait(timeout=5)
    server.terminate()
    try: server.wait(timeout=5)
    except subprocess.TimeoutExpired: server.kill(); server.wait(timeout=5)
