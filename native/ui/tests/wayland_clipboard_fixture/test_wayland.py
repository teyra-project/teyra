"""Start a task-owned headless compositor and inspect its Wayland globals."""
from pathlib import Path
import sys
import os
import select
import subprocess
import tempfile
import time

uid = 65534 if os.geteuid() == 0 else os.geteuid()
gid = 65534 if os.geteuid() == 0 else os.getegid()
def demote():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(gid)
        os.setuid(uid)

with tempfile.TemporaryDirectory(prefix='veyra-wayland-probe-') as directory:
    root = Path(directory)
    os.chown(root, uid, gid)
    root.chmod(0o700)
    config = root / 'config'
    config.write_text('output * bg #101521 solid_color\n')
    os.chown(config, uid, gid)
    env = os.environ.copy()
    for name in ('DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'SWAYSOCK'):
        env.pop(name, None)
    env.update(HOME=str(root), XDG_RUNTIME_DIR=str(root), XDG_CONFIG_HOME=str(root),
               WLR_BACKENDS='headless', WLR_RENDERER='pixman', WLR_LIBINPUT_NO_DEVICES='1')
    log = root / 'sway.log'
    with log.open('w') as output:
        compositor = subprocess.Popen(['sway', '--unsupported-gpu', '--config', str(config)],
                                      env=env, preexec_fn=demote, stdout=output, stderr=output)
    try:
        deadline = time.monotonic() + 30
        wayland = None
        while time.monotonic() < deadline:
            if compositor.poll() is not None:
                raise RuntimeError('compositor exited: ' + log.read_text(errors='replace'))
            candidates = [path for path in root.glob('wayland-*')
                          if path.is_socket()]
            if candidates:
                wayland = candidates[0].name
                break
            time.sleep(0.05)
        if wayland is None:
            raise RuntimeError('no Wayland socket: ' + log.read_text(errors='replace'))
        env['WAYLAND_DISPLAY'] = wayland
        binary = str(Path(sys.argv[1]).resolve())
        expected = env.get('VEYRA_EXPECTED_PROTOCOL')
        debug_env = env.copy()
        debug_env['WAYLAND_DEBUG'] = 'client'
        myself = subprocess.run([binary, 'safe_self'], env=debug_env, preexec_fn=demote,
                                capture_output=True, timeout=15)
        assert myself.returncode == 0 and myself.stdout == b'SELF_OK\n', myself.stderr[-3000:]
        if expected:
            assert ('wl_registry' in myself.stderr.decode(errors='replace')
                    and expected in myself.stderr.decode(errors='replace')), myself.stderr[-3000:]
            other = 'zwlr_data_control_manager_v1' if expected == 'ext_data_control_manager_v1' else 'ext_data_control_manager_v1'
            binds = [line for line in myself.stderr.decode(errors='replace').splitlines() if '.bind(' in line]
            assert any(expected in line for line in binds), binds
            assert not any(other in line for line in binds), binds
        print('VEYRA_WAYLAND_SELF_TRANSFER_AND_PROTOCOL_OK', expected, flush=True)
        if env.get('VEYRA_TRACE_IDLE'):
            trace = root / 'poll.trace'
            idle = subprocess.Popen(['strace', '-f', '-e', 'trace=ppoll,poll', '-o', str(trace),
                                     binary, 'safe_owner', 'idle'], env=env, preexec_fn=demote,
                                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                assert select.select([idle.stdout], [], [], 15)[0] and idle.stdout.readline() == b'READY\n'
                time.sleep(0.2)
                def polls():
                    data = trace.read_text(errors='replace')
                    return data.count('ppoll(') + data.count(' poll(')
                before = polls()
                time.sleep(2.2)
                after = polls()
                assert after - before <= 6, (before, after, trace.read_text(errors='replace')[-4000:])
                idle.stdin.write(b'quit\n'); idle.stdin.flush()
                assert idle.wait(timeout=5) == 0, idle.stderr.read()
                print('VEYRA_WAYLAND_IDLE_WAKEUPS_OK', after - before, flush=True)
            finally:
                if idle.poll() is None:
                    idle.terminate(); idle.wait(timeout=5)
        owner = subprocess.Popen([binary, 'safe_owner', 'Veyra 😀'], env=env, preexec_fn=demote,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            assert select.select([owner.stdout], [], [], 15)[0]
            line = owner.stdout.readline()
            assert line == b'READY\n', line
            result = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                    env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert result.returncode == 0 and result.stdout == 'Veyra 😀'.encode(), result.stderr
            upper = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=UTF-8'],
                                   env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert upper.returncode == 0 and upper.stdout == 'Veyra 😀'.encode(), upper.stderr
            print('VEYRA_WAYLAND_PROTOTYPE_WRITE_OK', flush=True)
            owner.stdin.write(b'write next value\n'); owner.stdin.flush()
            assert select.select([owner.stdout], [], [], 15)[0] and owner.stdout.readline() == b'WRITTEN\n'
            result = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                    env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert result.returncode == 0 and result.stdout == b'next value', result.stderr
            print('VEYRA_WAYLAND_REPLACE_OK', flush=True)
            primary = None
            try:
                for index in range(75):
                    replacement = subprocess.Popen(['wl-copy', '--foreground', '--primary', str(index)],
                                                   env=env, preexec_fn=demote,
                                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                    deadline = time.monotonic() + 3
                    while time.monotonic() < deadline:
                        current = subprocess.run(['wl-paste', '--primary', '--no-newline'], env=env,
                                                 preexec_fn=demote, capture_output=True, timeout=3)
                        if current.returncode == 0 and current.stdout == str(index).encode(): break
                        if replacement.poll() is not None: raise RuntimeError(replacement.stderr.read())
                        time.sleep(0.01)
                    else: raise RuntimeError('primary selection did not change')
                    if primary is not None:
                        primary.terminate(); primary.wait(timeout=5)
                    primary = replacement
                owner.stdin.write(b'write still alive\n'); owner.stdin.flush()
                assert select.select([owner.stdout], [], [], 15)[0] and owner.stdout.readline() == b'WRITTEN\n'
                current = subprocess.run(['wl-paste', '--no-newline'], env=env, preexec_fn=demote,
                                         capture_output=True, timeout=5)
                assert current.returncode == 0 and current.stdout == b'still alive', current.stderr
                print('VEYRA_WAYLAND_PRIMARY_CHURN_OK', flush=True)
            finally:
                if primary is not None:
                    primary.terminate(); primary.wait(timeout=5)
        finally:
            owner.terminate(); owner.wait(timeout=5)
        large = ('🙂漢a\n' * 70000).encode()
        source = root / 'large.txt'
        source.write_bytes(large)
        os.chown(source, uid, gid)
        owner = subprocess.Popen([binary, 'safe_owner_file', str(source)], env=env, preexec_fn=demote,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            assert select.select([owner.stdout], [], [], 15)[0] and owner.stdout.readline() == b'READY\n'
            closed = subprocess.run([binary, 'read_close'], env=env, preexec_fn=demote,
                                    capture_output=True, timeout=10)
            assert closed.returncode == 0, closed.stderr
            assert owner.poll() is None, 'closed reader killed clipboard owner'
            result = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                    env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert result.returncode == 0 and result.stdout == large, (result.returncode, result.stderr)
            print('VEYRA_WAYLAND_BOUNDED_SEND_AND_CLOSED_PIPE_OK', len(large), flush=True)
        finally:
            owner.terminate(); owner.wait(timeout=5)
        external = subprocess.Popen(['wl-copy', '--foreground', '--type', 'text/plain;charset=utf-8'],
                                    env=env, preexec_fn=demote, stdin=subprocess.PIPE,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            external.stdin.write('Привет Wayland'.encode()); external.stdin.close()
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                        capture_output=True, timeout=5)
                if result.returncode == 0 and result.stdout == 'Привет Wayland'.encode(): break
                if external.poll() is not None: raise RuntimeError(external.stderr.read())
                time.sleep(0.05)
            else: raise RuntimeError(('Wayland external read failed', result.stderr))
            print('VEYRA_WAYLAND_PROTOTYPE_READ_OK', flush=True)
            invalid = subprocess.run([binary, 'safe_invalid'], env=env, preexec_fn=demote,
                                     capture_output=True, timeout=15)
            assert invalid.returncode == 0 and invalid.stdout == b'INVALID_OK\n', invalid.stderr
            unchanged = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                       env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert unchanged.returncode == 0 and unchanged.stdout == 'Привет Wayland'.encode()
            print('VEYRA_WAYLAND_INVALID_WRITE_PRESERVES_OWNER_OK', flush=True)
        finally:
            external.terminate(); external.wait(timeout=5)
        external = subprocess.Popen(['wl-copy', '--foreground', '--type', 'text/plain;charset=UTF-8'],
                                    env=env, preexec_fn=demote, stdin=subprocess.PIPE,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            external.stdin.write('upper MIME 😀'.encode()); external.stdin.close()
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                        capture_output=True, timeout=5)
                if result.returncode == 0 and result.stdout == 'upper MIME 😀'.encode(): break
                if external.poll() is not None: raise RuntimeError(external.stderr.read())
                time.sleep(0.05)
            else: raise RuntimeError(('upper MIME read failed', result.stderr))
            print('VEYRA_WAYLAND_UPPER_MIME_OK', flush=True)
        finally:
            external.terminate(); external.wait(timeout=5)
        source.write_bytes(b'\xff\xfe')
        with source.open('rb') as stream:
            external = subprocess.Popen(['wl-copy', '--foreground', '--type', 'text/plain;charset=utf-8'],
                                        env=env, preexec_fn=demote, stdin=stream,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                listed = subprocess.run(['wl-paste', '--list-types'], env=env, preexec_fn=demote,
                                        capture_output=True, timeout=5)
                if listed.returncode == 0 and b'text/plain' in listed.stdout: break
                if external.poll() is not None: raise RuntimeError(external.stderr.read())
                time.sleep(0.05)
            else: raise RuntimeError('invalid UTF-8 owner did not start')
            sent = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                  env=env, preexec_fn=demote, capture_output=True, timeout=8)
            assert sent.returncode == 0 and sent.stdout == b'\xff\xfe', sent.stderr
            result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                    capture_output=True, timeout=8)
            assert result.returncode != 0, result.stdout
            print('VEYRA_WAYLAND_INVALID_UTF8_REJECTED_OK', flush=True)
        finally:
            external.terminate(); external.wait(timeout=5)
        source.write_bytes(large)
        with source.open('rb') as stream:
            external = subprocess.Popen(['wl-copy', '--foreground', '--type', 'text/plain;charset=utf-8'],
                                        env=env, preexec_fn=demote, stdin=stream,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                        capture_output=True, timeout=8)
                if result.returncode == 0 and result.stdout == large: break
                if external.poll() is not None: raise RuntimeError(external.stderr.read())
                time.sleep(0.05)
            else: raise RuntimeError(('Wayland large read failed', result.stderr))
            print('VEYRA_WAYLAND_LARGE_EXTERNAL_READ_OK', len(large), flush=True)
        finally:
            external.terminate(); external.wait(timeout=5)
        source.write_bytes(b'A' * (8 * 1024 * 1024 * 3 + 1))
        with source.open('rb') as stream:
            external = subprocess.Popen(['wl-copy', '--foreground', '--type', 'text/plain;charset=utf-8'],
                                        env=env, preexec_fn=demote, stdin=stream,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                listed = subprocess.run(['wl-paste', '--list-types'], env=env, preexec_fn=demote,
                                        capture_output=True, timeout=5)
                if listed.returncode == 0 and b'text/plain' in listed.stdout: break
                if external.poll() is not None: raise RuntimeError(external.stderr.read())
                time.sleep(0.05)
            else: raise RuntimeError('oversized owner did not start')
            sent = subprocess.run(['wl-paste', '--no-newline', '--type', 'text/plain;charset=utf-8'],
                                  env=env, preexec_fn=demote, capture_output=True, timeout=15)
            assert sent.returncode == 0 and len(sent.stdout) == 8 * 1024 * 1024 * 3 + 1
            result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                    capture_output=True, timeout=8)
            assert result.returncode != 0, len(result.stdout)
            print('VEYRA_WAYLAND_OVERSIZE_REJECTED_OK', flush=True)
        finally:
            external.terminate(); external.wait(timeout=5)
        stalled = subprocess.Popen([binary, 'stall_owner', 'unresponsive'], env=env, preexec_fn=demote,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            assert select.select([stalled.stdout], [], [], 15)[0] and stalled.stdout.readline() == b'READY\n'
            started = time.monotonic()
            result = subprocess.run([binary, 'safe_read'], env=env, preexec_fn=demote,
                                    capture_output=True, timeout=8)
            elapsed = time.monotonic() - started
            assert result.returncode != 0 and 2.5 <= elapsed < 5, (result.returncode, elapsed)
            print('VEYRA_WAYLAND_STALLED_OWNER_TIMEOUT_OK', flush=True)
        finally:
            stalled.terminate(); stalled.wait(timeout=5)
        churn = subprocess.run([binary, 'safe_churn'], env=env, preexec_fn=demote,
                               capture_output=True, timeout=30)
        assert churn.returncode == 0 and churn.stdout == b'CHURN_OK\n', churn.stderr
        print('VEYRA_WAYLAND_WORKER_CHURN_OK', flush=True)
        print('VEYRA_WAYLAND_PRIVATE_COMPOSITOR_OK', flush=True)
    finally:
        compositor.terminate()
        try:
            compositor.wait(timeout=5)
        except subprocess.TimeoutExpired:
            compositor.kill()
            compositor.wait(timeout=5)
