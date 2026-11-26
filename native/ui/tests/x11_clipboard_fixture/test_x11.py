"""Exercise the clipboard worker against real xclip on a private Xvfb server."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import select
import sys
import os
import subprocess
import tempfile
import time

binary_dir = Path(sys.argv[1]).resolve() if len(sys.argv) == 2 else Path(__file__).parent / 'target/debug'
binary = binary_dir / 'teyra-x11-clipboard-probe'
read_fd, write_fd = os.pipe()
xvfb = subprocess.Popen(['Xvfb', '-displayfd', str(write_fd), '-screen', '0', '640x480x24', '-nolisten', 'tcp', '-ac'],
                        pass_fds=(write_fd,), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
os.close(write_fd)
env = os.environ.copy()
processes = []
try:
    if not select.select([read_fd], [], [], 15)[0]: raise RuntimeError('private Xvfb did not start')
    display_number = os.read(read_fd, 64).decode().strip()
    if not display_number.isdigit(): raise RuntimeError('invalid Xvfb display')
    env['DISPLAY'] = ':' + display_number
    with tempfile.TemporaryDirectory(prefix='teyra-x11-test-') as folder:
        root = Path(folder)
        def ready(proc, expected=b'READY\n'):
            if not select.select([proc.stdout], [], [], 10)[0]:
                raise RuntimeError('X11 fixture did not respond')
            line = proc.stdout.readline()
            if line != expected:
                raise RuntimeError(('unexpected fixture response', line, proc.poll()))
        def owner(text):
            file = root/'owner.txt'; file.write_bytes(text)
            proc = subprocess.Popen([str(binary), 'owner', str(file)], env=env, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            processes.append(proc)
            ready(proc)
            return proc
        def xclip_read():
            result = subprocess.run(['xclip','-selection','clipboard','-o','-target','UTF8_STRING'],
                                    env=env, capture_output=True, timeout=20)
            assert result.returncode == 0, (result.returncode, result.stderr[-1000:])
            return result.stdout
        def close(proc):
            proc.stdin.write(b'quit\n'); proc.stdin.flush()
            out, err = proc.communicate(timeout=10)
            assert proc.returncode == 0, (proc.returncode,out,err)
            processes.remove(proc)
        small = 'Привет 😀\n\x00hello'.encode()
        proc = owner(small)
        assert xclip_read() == small
        close(proc)
        print('TEYRA_X11_OWNER_SMALL_OK', flush=True)
        large = ('🙂漢a\n' * 70000).encode()
        proc = owner(large)
        protocol = subprocess.run([str(binary_dir / 'targets_requestor'), 'large'], env=env,
                                  capture_output=True, timeout=20)
        assert protocol.returncode == 0, (protocol.stdout, protocol.stderr)
        print(protocol.stdout.decode().strip(), flush=True)
        with ThreadPoolExecutor(max_workers=3) as pool:
            assert all(value == large for value in pool.map(lambda _: xclip_read(), range(3)))
        close(proc)
        print('TEYRA_X11_OWNER_INCR_CONCURRENT_OK', len(large), flush=True)
        for value in (small, large):
            file = root/'external.txt'; file.write_bytes(value)
            with file.open('rb') as stream:
                proc = subprocess.Popen(['xclip','-selection','clipboard','-quiet','-i'],
                                        env=env, stdin=stream, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            processes.append(proc)
            for _ in range(100):
                if proc.poll() is not None: raise RuntimeError(('xclip exited', proc.stderr.read()))
                try:
                    if xclip_read() == value: break
                except (AssertionError, subprocess.TimeoutExpired):
                    pass
                time.sleep(0.025)
            else: raise RuntimeError('external xclip owner not ready')
            result = subprocess.run([str(binary),'read'], env=env, capture_output=True, timeout=20)
            assert result.returncode == 0 and result.stdout == value, (result.returncode,result.stderr[-2000:],len(result.stdout),len(value))
            proc.terminate(); proc.wait(timeout=5); processes.remove(proc)
        print('TEYRA_X11_EXTERNAL_SMALL_AND_INCR_OK', len(large), flush=True)
        latin = 'Café Æ'.encode()
        proc = owner(latin)
        protocol = subprocess.run([str(binary_dir / 'targets_requestor'), 'small'], env=env,
                                  capture_output=True, timeout=20)
        assert protocol.returncode == 0, (protocol.stdout, protocol.stderr)
        print(protocol.stdout.decode().strip(), flush=True)
        legacy = subprocess.run(['xclip','-selection','clipboard','-o','-target','STRING'],
                                env=env, capture_output=True, timeout=10)
        assert legacy.returncode == 0 and legacy.stdout == b'Caf\xe9 \xc6', (legacy.returncode, legacy.stdout, legacy.stderr)
        close(proc)
        print('TEYRA_X11_LATIN1_OUTPUT_OK', flush=True)

        manager_binary = binary_dir / 'clipboard_manager'
        def manager(mode):
            proc = subprocess.Popen([str(manager_binary), mode], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, bufsize=0)
            processes.append(proc)
            ready(proc)
            return proc
        def stop_manager(proc):
            proc.terminate(); proc.wait(timeout=5); processes.remove(proc)
        values = [('save', small), ('save_multiple', latin)]
        if env.get('TEYRA_X11_MANAGER_LARGE', '1') == '1': values.append(('save', large))
        for mode, value in values:
            manager_process = manager(mode)
            proc = owner(value)
            close(proc)
            ready(manager_process, b'REQUEST\n')
            ready(manager_process, ('SAVED %d\n' % len(value)).encode())
            assert xclip_read() == value
            stop_manager(manager_process)
            print('TEYRA_X11_MANAGER_SAVED', mode, len(value), flush=True)
        for mode in ('refuse', 'stall'):
            manager_process = manager(mode)
            proc = owner(b'bounded-handoff')
            started = time.monotonic()
            close(proc)
            elapsed = time.monotonic() - started
            ready(manager_process, b'REQUEST\n')
            assert elapsed < 8, (mode, elapsed)
            if mode == 'stall': assert elapsed >= 2.5, elapsed
            stop_manager(manager_process)
        print('TEYRA_X11_MANAGER_REFUSAL_AND_TIMEOUT_OK', flush=True)

        manager_process = manager('race')
        former = owner(b'old-value')
        former.stdin.write(b'quit\n'); former.stdin.flush()
        ready(manager_process, b'REQUEST\n')
        time.sleep(0.03)
        file = root/'race-owner.txt'; file.write_bytes(b'new-value')
        with file.open('rb') as stream:
            current = subprocess.Popen(['xclip','-selection','clipboard','-quiet','-i'],
                                       env=env, stdin=stream, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        processes.append(current)
        for _ in range(100):
            if xclip_read() == b'new-value': break
            time.sleep(0.025)
        else: raise RuntimeError('race owner not ready')
        manager_process.stdin.write(b'continue\n'); manager_process.stdin.flush()
        out, err = former.communicate(timeout=10)
        assert former.returncode == 0, (former.returncode, out, err)
        processes.remove(former)
        ready(manager_process, b'RACE_REFUSED\n')
        assert xclip_read() == b'new-value'
        current.terminate(); current.wait(timeout=5); processes.remove(current)
        stop_manager(manager_process)
        print('TEYRA_X11_MANAGER_TAKEOVER_RACE_OK', flush=True)

        watch = subprocess.Popen([str(binary),'watch'], env=env, stdin=subprocess.PIPE,
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        processes.append(watch)
        ready(watch)
        epoch = subprocess.Popen([str(binary_dir / 'targets_requestor'), 'epochs'], env=env,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        processes.append(epoch)
        if not select.select([epoch.stdout], [], [], 10)[0]:
            raise RuntimeError('timestamp requestor did not respond')
        initial = epoch.stdout.readline().decode().strip()
        assert initial.startswith('INITIAL '), initial
        watch.stdin.write(b'write newer\n'); watch.stdin.flush()
        ready(watch, b'WROTE\n')
        epoch.stdin.write(b'continue\n'); epoch.stdin.flush()
        out, err = epoch.communicate(timeout=10)
        assert epoch.returncode == 0 and out == b'TEYRA_X11_OWNERSHIP_EPOCH_OK\n', (out, err)
        processes.remove(epoch)
        close(watch)
        print('TEYRA_X11_OWNERSHIP_EPOCH_OK', flush=True)

        rogue = binary_dir / 'untrusted_owner'
        for mode in ('latin1','stale_notify','bad_utf8','bad_incr_size','bad_incr_format','refuse','stall'):
            proc = subprocess.Popen([str(rogue),mode], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            processes.append(proc)
            ready(proc)
            started = time.monotonic()
            result = subprocess.run([str(binary),'read'], env=env, capture_output=True, timeout=8)
            elapsed = time.monotonic() - started
            if mode == 'latin1':
                assert result.returncode == 0 and result.stdout == 'Café'.encode(), (mode,result.returncode,result.stderr)
            elif mode == 'stale_notify':
                assert result.returncode == 0 and result.stdout == b'fresh-owner', (mode,result.returncode,result.stderr)
            else:
                assert result.returncode != 0 and elapsed < 5, (mode,result.returncode,elapsed,result.stderr)
                if mode == 'stall': assert elapsed >= 2.5, elapsed
            proc.terminate(); proc.wait(timeout=5); processes.remove(proc)
        print('TEYRA_X11_UNTRUSTED_OWNER_AND_TIMEOUT_OK', flush=True)

        manager_process = manager('save')
        watch = subprocess.Popen([str(binary),'watch'], env=env, stdin=subprocess.PIPE,
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        processes.append(watch)
        ready(watch)
        value = b'new-owner'
        file = root/'new-owner.txt'; file.write_bytes(value)
        with file.open('rb') as stream:
            proc = subprocess.Popen(['xclip','-selection','clipboard','-quiet','-i'],
                                    env=env, stdin=stream, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        processes.append(proc)
        for _ in range(100):
            if xclip_read() == value: break
            time.sleep(0.025)
        else: raise RuntimeError('new owner not ready')
        rejected = subprocess.run([str(binary),'invalid'], env=env, capture_output=True, timeout=8)
        assert rejected.returncode == 0 and rejected.stdout == b'INVALID_REJECTED\n', rejected.stderr
        assert xclip_read() == value
        watch.stdin.write(b'read\n'); watch.stdin.flush()
        ready(watch, b'READ new-owner\n')
        close(watch)
        assert xclip_read() == value
        assert manager_process.poll() is None and not select.select([manager_process.stdout], [], [], 0.2)[0]
        proc.terminate(); proc.wait(timeout=5); processes.remove(proc)
        stop_manager(manager_process)
        print('TEYRA_X11_OWNER_TAKEOVER_AND_INVALID_WRITE_OK', flush=True)
        print('TEYRA_X11_MANAGER_SKIPS_NEW_OWNER_OK', flush=True)
        churn_timeout = int(env.get('TEYRA_X11_CHURN_TIMEOUT_SECONDS', '30'))
        if not 1 <= churn_timeout <= 600: raise ValueError('invalid churn timeout')
        churn = subprocess.run([str(binary),'churn'], env=env, capture_output=True, timeout=churn_timeout)
        assert churn.returncode == 0 and churn.stdout == b'CHURN_OK\n', (churn.returncode,churn.stderr)
        print('TEYRA_X11_WORKER_CHURN_OK', flush=True)
finally:
    os.close(read_fd)
    for proc in processes:
        proc.terminate()
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    xvfb.terminate()
    try: xvfb.wait(timeout=5)
    except subprocess.TimeoutExpired: xvfb.kill(); xvfb.wait()
print('TEYRA_X11_PRIVATE_DISPLAY_CLEANED', flush=True)
