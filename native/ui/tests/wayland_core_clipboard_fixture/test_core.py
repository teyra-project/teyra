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
        if launcher:
            wait('CORE_PRIVILEGED_GLOBALS_HIDDEN_OK\n')
            print('VEYRA_CORE_WAYLAND_PRIVILEGED_GLOBALS_HIDDEN_OK',flush=True)
        tree=run(['swaymsg','-r','-t','get_tree'],env)
        window=find(json.loads(tree.stdout));assert window and window.get('pid')==child.pid,tree.stdout
        result=run(['wtype','-s','500','-M','ctrl','-k','c','-m','ctrl','-s','100'],env)
        assert result.returncode==0,result.stderr
        wait('CORE_COPY Ok(true)\n')
        copied=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
        assert copied.returncode==0 and copied.stdout=='Veyra core 😀'.encode(),(copied.stdout,copied.stderr)
        result=run(['wtype','-s','500','-M','ctrl','-k','v','-m','ctrl','-s','100'],env)
        assert result.returncode==0,result.stderr
        wait('CORE_PASTE Ok(Some("Veyra core 😀"))\n')
        external=subprocess.Popen(['wl-copy','--foreground','--type','text/plain;charset=utf-8'],
                                  env=env,preexec_fn=demote,stdin=subprocess.PIPE,
                                  stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
        try:
            external.stdin.write('External clipboard ✓'.encode());external.stdin.close()
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                probe=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
                if probe.returncode==0 and probe.stdout=='External clipboard ✓'.encode():break
                if external.poll() is not None:raise RuntimeError(external.stderr.read())
                time.sleep(.05)
            else:raise RuntimeError('external clipboard not ready')
            result=run(['wtype','-s','500','-M','ctrl','-k','v','-m','ctrl','-s','100'],env)
            assert result.returncode==0,result.stderr
            wait('CORE_PASTE Ok(Some("External clipboard ✓"))\n')
            print('VEYRA_CORE_WAYLAND_EXTERNAL_PASTE_OK',flush=True)
            delayed=subprocess.Popen(['wtype','-s','500','-M','ctrl','-k','d','-m','ctrl','-s','1500'],
                                     env=env,preexec_fn=demote,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
            try:
                wait('CORE_DELAYED_COPY_REQUEST\n')
                switched=run(['swaymsg','-r','workspace number 2'],env)
                assert switched.returncode==0,switched.stderr
                wait('CORE_DELAYED_COPY Ok(false)\n')
                unchanged=run(['wl-paste','--no-newline','--type','text/plain;charset=utf-8'],env)
                assert unchanged.returncode==0 and unchanged.stdout=='External clipboard ✓'.encode(),unchanged.stderr
                assert delayed.wait(timeout=5)==0,delayed.stderr.read()
                print('VEYRA_CORE_WAYLAND_LOST_FOCUS_REJECTED_OK',flush=True)
            finally:
                if delayed.poll() is None:delayed.terminate();delayed.wait(timeout=5)
        finally:
            external.terminate();external.wait(timeout=5)
        result=run(['swaymsg','-r',f'[con_id={window["id"]}] kill'],env)
        assert result.returncode==0,result.stderr
        assert child.wait(timeout=15)==0,err.read_text(errors='replace')
        print('VEYRA_CORE_WAYLAND_SELF_COPY_OK',flush=True)
    finally:
        if child is not None and child.poll() is None:child.kill();child.wait(timeout=5)
        compositor.terminate()
        try:compositor.wait(timeout=5)
        except subprocess.TimeoutExpired:compositor.kill();compositor.wait(timeout=5)
