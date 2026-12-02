#!/usr/bin/env python3
"""Exercise the native iOS share initializer in a disposable simulator.

Uses a minimal Swift test host; no application project or real data is touched.
The SDK, simulator runtime and a simulator-capable Teyra compiler are required.
"""
import argparse
import os
from pathlib import Path
import plistlib
import queue
import shutil
import subprocess
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parent.parent


def run(*args, **kwargs):
    return subprocess.run(args, check=True, text=True, **kwargs)


def output(*args):
    return run(*args, stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout.strip()


def build_app(directory, compiler):
    app = directory / 'ShareProbe.app'
    frameworks = app / 'Frameworks'
    frameworks.mkdir(parents=True)
    sdk = output('xcrun', '--sdk', 'iphonesimulator', '--show-sdk-path')
    clang = output('xcrun', '--sdk', 'iphonesimulator', '--find', 'clang')
    env = os.environ.copy()
    env.setdefault('TEYRA_STD_SOURCE_DIR', str(ROOT / 'std'))
    env['SDKROOT'] = sdk
    env['TEYRA_CLANG'] = clang
    dylib = frameworks / 'libteyra-share.dylib'
    run(compiler, 'build', 'tests/ios_share_abi_probe.te', '--lib', '--target',
        'aarch64-apple-ios15.0-simulator', '-o', str(dylib), cwd=ROOT, env=env)
    run('install_name_tool', '-id', '@rpath/libteyra-share.dylib', str(dylib))
    run('xcrun', '--sdk', 'iphonesimulator', 'swiftc', '-parse-as-library',
        '-module-cache-path', str(directory / 'module-cache'), '-target',
        'arm64-apple-ios15.0-simulator', '-sdk', sdk,
        str(ROOT / 'tests/ios_share_abi_host.swift'), '-L', str(frameworks),
        '-lteyra-share', '-Xlinker', '-rpath', '-Xlinker', '@executable_path/Frameworks',
        '-o', str(app / 'ShareProbe'))
    info = {'CFBundleIdentifier': 'dev.teyra.test.shareabi', 'CFBundleExecutable': 'ShareProbe',
            'CFBundleName': 'ShareProbe', 'CFBundlePackageType': 'APPL', 'CFBundleVersion': '1',
            'CFBundleShortVersionString': '1.0', 'LSRequiresIPhoneOS': True,
            'MinimumOSVersion': '15.0', 'UIDeviceFamily': [1, 2], 'UILaunchScreen': {},
            'UIApplicationSceneManifest': {'UIApplicationSupportsMultipleScenes': False,
                'UISceneConfigurations': {'UIWindowSceneSessionRoleApplication': [
                    {'UISceneConfigurationName': 'Default', 'UISceneDelegateClassName': 'TestScene'}]}}}
    (app / 'Info.plist').write_bytes(plistlib.dumps(info))
    run('codesign', '--force', '--sign', '-', str(dylib))
    run('codesign', '--force', '--sign', '-', str(app))
    return app


def execute(app, screenshot, device_type, runtime):
    bundle = 'dev.teyra.test.shareabi'
    device = output('xcrun', 'simctl', 'create', 'Teyra share ABI test', device_type, runtime)
    process = None
    try:
        run('xcrun', 'simctl', 'boot', device)
        run('xcrun', 'simctl', 'bootstatus', device, '-b')
        run('xcrun', 'simctl', 'install', device, str(app))
        process = subprocess.Popen(['xcrun', 'simctl', 'launch', '--console', device, bundle],
                                   text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        lines = queue.Queue()
        def collect():
            for line in process.stdout:
                lines.put(line)
            lines.put(None)
        threading.Thread(target=collect, daemon=True).start()
        requested = False
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            try:
                line = lines.get(timeout=1)
            except queue.Empty:
                continue
            if line is None:
                raise RuntimeError('Share host exited before presentation')
            print(line, end='', flush=True)
            if 'SHARE_REQUESTED' in line:
                requested = True
            if 'SHARE_ERROR' in line or 'SHARE_HOST_ERROR' in line or 'SHARE_NOT_VISIBLE' in line:
                raise RuntimeError('Native share presentation failed')
            if 'SHARE_VISIBLE' in line:
                if not requested:
                    raise RuntimeError('Presentation reported without successful request')
                if screenshot:
                    run('xcrun', 'simctl', 'io', device, 'screenshot', screenshot)
                print('PASS: native text share sheet became visible', flush=True)
                return
        raise RuntimeError('Timed out waiting for native share sheet')
    finally:
        if process:
            subprocess.run(['xcrun', 'simctl', 'terminate', device, bundle], capture_output=True)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=10)
        subprocess.run(['xcrun', 'simctl', 'shutdown', device], capture_output=True)
        deleted = subprocess.run(['xcrun', 'simctl', 'delete', device], capture_output=True, text=True)
        if deleted.returncode:
            print('Simulator cleanup failed:', deleted.stderr, flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--teyra-bin', default=os.environ.get('TEYRA_BIN', 'teyra'))
    parser.add_argument('--app', type=Path, help='Use an already built test app')
    parser.add_argument('--screenshot', help='Optional screenshot path for inspection')
    parser.add_argument('--device-type', default=os.environ.get('TEYRA_IOS_DEVICE_TYPE', 'com.apple.CoreSimulator.SimDeviceType.iPhone-17'))
    parser.add_argument('--runtime', default=os.environ.get('TEYRA_IOS_RUNTIME', 'com.apple.CoreSimulator.SimRuntime.iOS-27-2'))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='teyra-share-abi-', dir='/private/tmp') as temp:
        app = args.app if args.app else build_app(Path(temp), args.teyra_bin)
        execute(app, args.screenshot, args.device_type, args.runtime)


if __name__ == '__main__':
    main()
