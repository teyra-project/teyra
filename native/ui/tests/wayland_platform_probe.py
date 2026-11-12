#!/usr/bin/env python3
"""Start an isolated headless Weston compositor and present one native frame.

Pass the compiled software-platform probe executable as argv[1]. This verifies
window creation and successful presentation; it does not inspect pixels or
exercise accessibility/IME.
"""
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

program = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="veyra-wayland-ui-") as temp:
    runtime = Path(temp) / "runtime"
    runtime.mkdir(mode=0o700)
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.update(XDG_RUNTIME_DIR=str(runtime), WAYLAND_DISPLAY="wayland-veyra", WINIT_UNIX_BACKEND="wayland")
    log = Path(temp) / "weston.log"
    with log.open("w") as output:
        compositor = subprocess.Popen(["weston", "--backend=headless-backend.so", "--socket=wayland-veyra", "--idle-time=0", "--no-config"], env=env, stdout=output, stderr=output)
    try:
        deadline = time.monotonic() + 20
        while not (runtime / "wayland-veyra").exists():
            if compositor.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("headless Weston failed: " + log.read_text(errors="replace"))
            time.sleep(0.05)
        result = subprocess.run([str(program), "--smoke"], env=env, text=True, capture_output=True, timeout=30)
        if result.returncode or "SOFTWARE_WINDOW_SMOKE_OK" not in result.stdout:
            raise RuntimeError(f"Wayland presentation failed: {result.stdout}\n{result.stderr}")
        print("VEYRA_WAYLAND_SOFTWARE_UI_OK")
    finally:
        compositor.terminate()
        try: compositor.wait(timeout=5)
        except subprocess.TimeoutExpired: compositor.kill(); compositor.wait(timeout=5)
