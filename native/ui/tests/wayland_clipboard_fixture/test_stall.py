"""Bound a nonresponsive compositor handshake on an isolated Unix socket."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix='veyra-wayland-stalled-') as folder:
    path = str(Path(folder) / 'wayland')
    stop = threading.Event()
    held = []
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(path)
    server.listen(8)
    server.settimeout(0.1)
    def accept():
        while not stop.is_set():
            try:
                connection, _ = server.accept()
                held.append(connection)
            except TimeoutError:
                pass
    thread = threading.Thread(target=accept)
    thread.start()
    try:
        env = os.environ.copy()
        env.update(WAYLAND_DISPLAY=path)
        env.pop('WAYLAND_SOCKET', None)
        started = time.monotonic()
        result = subprocess.run([binary, 'safe_timeout_churn'], env=env, capture_output=True, timeout=12)
        elapsed = time.monotonic() - started
        assert result.returncode == 0 and result.stdout == b'TIMEOUT_CHURN_OK\n', result.stderr
        assert len(held) == 2 and 5.5 <= elapsed < 9, (len(held), elapsed)
        print('VEYRA_WAYLAND_STALLED_COMPOSITOR_AND_THREAD_CLEANUP_OK', flush=True)
    finally:
        stop.set()
        thread.join(timeout=2)
        for connection in held:
            connection.close()
        server.close()
