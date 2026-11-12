"""Exercise the standard Wayland clipboard on a private headless Sway."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

binary=str(Path(sys.argv[1]).resolve())
uid=65534 if os.geteuid()==0 else os.geteuid()
gid=65534 if os.geteuid()==0 else os.getegid()
def demote():
    if os.geteuid()==0:
        os.setgroups([]);os.setgid(gid);os.setuid(uid)
def run(cmd,env):
    return subprocess.run(cmd,env=env,preexec_fn=demote,capture_output=True,timeout=15)
def find(node):
    if node.get('name')=='Veyra core clipboard probe': return node
    for child in node.get('nodes',[])+node.get('floating_nodes',[]):
        value=find(child)
        if value: return value
    return None
with tempfile.TemporaryDirectory(prefix='veyra-core-wayland-') as directory:
    root=Path(directory)
    if os.geteuid()==0: os.chown(root,uid,gid)
    root.chmod(0o700)
    config=root/'config';config.write_text('output * bg #101521 solid_color\ndefault_border none\n')
    if os.geteuid()==0: os.chown(config,uid,gid)
    env=os.environ.copy()
    for name in ('DISPLAY','WAYLAND_DISPLAY','WAYLAND_SOCKET','SWAYSOCK','I3SOCK','DBUS_SESSION_BUS_ADDRESS'):env.pop(name,None)
    env.update(HOME=str(root),XDG_RUNTIME_DIR=str(root),XDG_CONFIG_HOME=str(root),
               WLR_BACKENDS='headless',WLR_RENDERER='pixman',WLR_LIBINPUT_NO_DEVICES='1',WINIT_UNIX_BACKEND='wayland')
    log=root/'sway.log'
    with log.open('w') as output:
        compositor=subprocess.Popen(['sway','--unsupported-gpu','--config',str(config)],env=env,preexec_fn=demote,stdout=output,stderr=output)
    child=None
    try:
        deadline=time.monotonic()+30
        while time.monotonic()<deadline:
            if compositor.poll() is not None:raise RuntimeError(log.read_text(errors='replace'))
            wayland=[p for p in root.glob('wayland-*') if p.is_socket()]
            ipc=[p for p in root.glob('sway-ipc.*.sock') if p.is_socket()]
            if wayland and ipc:
                env.update(WAYLAND_DISPLAY=wayland[0].name,SWAYSOCK=str(ipc[0]));break
            time.sleep(.05)
        else:raise RuntimeError('no compositor socket')
        out,err=root/'stdout',root/'stderr'
        launcher=env.get('VEYRA_SECURITY_LAUNCHER')
        if launcher:
            env['VEYRA_ASSERT_SANDBOX']='1'
        command=[launcher,binary] if launcher else [binary]
        with out.open('w') as stdout,err.open('w') as stderr:
            child=subprocess.Popen(command,env=env,preexec_fn=demote,stdout=stdout,stderr=stderr)
        def wait(marker):
            deadline=time.monotonic()+20
            while time.monotonic()<deadline:
                data=out.read_text(errors='replace')
                if marker in data:return data
                if child.poll() is not None:raise RuntimeError((data,err.read_text(errors='replace')))
                time.sleep(.05)
            raise RuntimeError(('timeout',marker,data,err.read_text(errors='replace')))
        wait('CORE_READY\n')
        if launcher: wait('CORE_PRIVILEGED_GLOBALS_HIDDEN_OK\n')
        def key(value, marker, count=1, hold_ms=100):
            result=run(['wtype','-s','500','-M','ctrl','-k',value,'-m','ctrl','-s',str(hold_ms)],env)
            assert result.returncode==0,result.stderr
            deadline=time.monotonic()+15
            while time.monotonic()<deadline:
                data=out.read_text(errors='replace')
                if data.count(marker)>=count:return
                if child.poll() is not None:raise RuntimeError((data,err.read_text(errors='replace')))
                time.sleep(.05)
            raise RuntimeError(('timeout',marker,data,err.read_text(errors='replace')))
        key('c','CORE_COPY Ok(true)\n')
        copied=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
        assert copied.returncode==0 and copied.stdout=='Veyra core 😀'.encode(),copied.stderr
        key('i','CORE_INVALID false\n')
        key('o','CORE_OVERSIZE_WRITE false\n')
        copied=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
        assert copied.returncode==0 and copied.stdout=='Veyra core 😀'.encode(),copied.stderr
        print('VEYRA_CORE_INVALID_WRITE_PRESERVES_OWNER_OK',flush=True)
        key('g','CORE_LARGE_COPY true\n')
        large=('🙂漢a\n'*70000).encode()
        reader=subprocess.Popen(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env=env,
                                preexec_fn=demote,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        assert reader.stdout.read(1)
        reader.stdout.close()
        try: reader.wait(timeout=10)
        except subprocess.TimeoutExpired: reader.kill();reader.wait(timeout=5)
        assert child.poll() is None,'closed consumer killed UI host'
        copied=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
        assert copied.returncode==0 and copied.stdout==large,(len(copied.stdout),copied.stderr)
        key('l','CORE_LARGE_READ true\n')
        print('VEYRA_CORE_LARGE_SELF_AND_CLOSED_PIPE_OK',len(large),flush=True)
        source=root/'external'; source.write_bytes(b'\xff\xfe')
        if os.geteuid()==0:os.chown(source,uid,gid)
        def owner_for_file(expected):
            with source.open('rb') as stream:
                owner=subprocess.Popen(['wl-copy','--foreground','--type','text/plain;charset=utf-8'],env=env,
                                       preexec_fn=demote,stdin=stream,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            deadline=time.monotonic()+15
            while time.monotonic()<deadline:
                received=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
                if received.returncode==0 and received.stdout==expected: return owner
                if owner.poll() is not None:raise RuntimeError(owner.stderr.read())
                time.sleep(.05)
            owner.terminate();owner.wait(timeout=5);raise RuntimeError('external clipboard not ready')
        owner=owner_for_file(b'\xff\xfe')
        try:
            key('b','CORE_EMPTY true\n',1)
        finally:owner.terminate();owner.wait(timeout=5)
        print('VEYRA_CORE_INVALID_UTF8_REJECTED_OK',flush=True)
        oversized=b'A'*(8*1024*1024*3+1)
        source.write_bytes(oversized)
        owner=owner_for_file(oversized)
        try:
            key('b','CORE_EMPTY true\n',2)
        finally:owner.terminate();owner.wait(timeout=5)
        print('VEYRA_CORE_OVERSIZE_READ_REJECTED_OK',flush=True)
        staller_path=env.get('VEYRA_STALL_FIXTURE')
        if staller_path:
            staller=subprocess.Popen([staller_path,'stall_owner','stalled'],env=env,preexec_fn=demote,
                                     stdout=subprocess.PIPE,stderr=subprocess.PIPE)
            try:
                import select
                assert select.select([staller.stdout],[],[],15)[0] and staller.stdout.readline()==b'READY\n'
                started=time.monotonic()
                key('b','CORE_EMPTY true\n',3,hold_ms=4000)
                elapsed=time.monotonic()-started
                assert 3 <= elapsed < 7,elapsed
                print('VEYRA_CORE_STALLED_OWNER_TIMEOUT_OK',flush=True)
            finally:staller.terminate();staller.wait(timeout=5)
            key('c','CORE_COPY Ok(true)\n',2)
            key('v','CORE_PASTE Ok(Some("Veyra core 😀"))\n',1)
            print('VEYRA_CORE_POST_TIMEOUT_RECOVERY_OK',flush=True)
        result=run(['swaymsg','-r','[title="^Veyra core clipboard probe$"] kill'],env)
        assert result.returncode==0,result.stderr
        assert child.wait(timeout=15)==0,err.read_text(errors='replace')
        print('VEYRA_CORE_SANDBOX_SAFETY_OK',flush=True)
    finally:
        if child is not None and child.poll() is None:child.kill();child.wait(timeout=5)
        compositor.terminate()
        try:compositor.wait(timeout=5)
        except subprocess.TimeoutExpired:compositor.kill();compositor.wait(timeout=5)
