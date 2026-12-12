"""Exercise real Xcode buffering and the nested Teyra compiler, without installing an app.

Requires macOS, Xcode and an available iOS simulator. Run with the CLI path.
"""

import os
from pathlib import Path
import plistlib
import pty
import re
import select
import signal
import subprocess
import sys
import tempfile
import time


def check(cli, root):
    subprocess.run([cli, "create", "progress", "--type", "ui", "--platforms", "ios"],
                   cwd=root, check=True, stdout=subprocess.DEVNULL)
    app = root / "progress"
    # Simulate an older generated project. Only the plist sent to Xcode
    # should gain the display setting, leaving the user's file untouched.
    source = app / "ios/TeyraMobile/Info.plist"
    settings = plistlib.loads(source.read_bytes())
    assert settings.pop("CADisableMinimumFrameDurationOnPhone") is True
    original = plistlib.dumps(settings)
    source.write_bytes(original)
    script = app / "ios/build_dylib.sh"
    # Xcode holds shell output until the whole phase exits. Keep it open after
    # compilation, then force a known failure so simctl cannot install anything.
    with script.open("a") as output:
        output.write(r"""
test -s "$TEYRA_DEV_JSX_REPORT"
test "$(plutil -extract CADisableMinimumFrameDurationOnPhone raw -o - "$INFOPLIST_FILE")" = true
test -s "$BUILT_PRODUCTS_DIR/$FRAMEWORKS_FOLDER_PATH/libteyraapp.dylib"
test -s "$BUILT_PRODUCTS_DIR/$FRAMEWORKS_FOLDER_PATH/libteyraapp.h"
printf '%s' "$TEYRA_XCODE_PROGRESS" > "$SRCROOT/progress-path"
sleep 1
echo 'error: expected failure before simulator install' >&2
exit 1
""")
    env = dict(os.environ, TERM="xterm-256color", NO_COLOR="1", CI="false")
    env.pop("TEYRA_BUILD_PROGRESS", None)
    master, slave = pty.openpty()
    process = subprocess.Popen([cli, "run", "--dev", "--target", "ios-simulator"],
                               cwd=app, env=env, stdin=slave, stdout=slave, stderr=slave,
                               start_new_session=True)
    try:
        marker = app / "ios/progress-path"
        output = bytearray()
        during = False
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output.extend(os.read(master, 65536))
                if b"check types" in output and not marker.exists():
                    during = True
            elif process.poll() is not None:
                break
        else:
            raise AssertionError("iOS development build timed out")
        text = output.decode(errors="replace")
        assert process.returncode != 0 and marker.is_file(), text[-1600:]
        assert source.read_bytes() == original
        assert during, "Teyra phases only appeared after Xcode finished"
        assert re.search(r"check types[^\r\n]+[1-9][0-9]* ms|check types[^\r\n]+\d+\.\ds", text)
        assert "IDERunDestination: Supported platforms for the buildables" not in text
        assert "expected failure before simulator install" in text, text[-1600:]
        assert "iOS build failed" in text and not Path(marker.read_text()).exists()
    finally:
        if process.poll() is None:
            os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=10)
        os.close(master)
        os.close(slave)


def cache_check(cli, root):
    app = root / "progress"
    output = root / "cached"
    output.mkdir()
    sdk = ["xcrun", "--sdk", "iphoneos"]
    env = dict(os.environ, PLATFORM_NAME="iphoneos", CODE_SIGNING_ALLOWED="NO",
               SDKROOT=subprocess.check_output(sdk + ["--show-sdk-path"], text=True).strip(),
               TEYRA_CLANG=subprocess.check_output(sdk + ["--find", "clang"], text=True).strip())
    library = output / "libteyraapp.dylib"
    header = library.with_suffix(".h")

    def compile_app(name, success=True):
        report = output / f"{name}.json"
        command = [cli, "app", "build", "--target", "ios-device", "--release",
                   "--swift-output", str(output / "TeyraMobileApp.swift"), "-o", str(library)]
        result = subprocess.run(command, cwd=app, capture_output=True, text=True, timeout=180,
                                env=dict(env, TEYRA_DEV_JSX_REPORT=str(report)))
        assert (result.returncode == 0) == success, result.stderr[-1500:]
        if success:
            assert report.stat().st_size and header.stat().st_size and library.stat().st_size
        else:
            assert not report.exists()
        return result.stderr

    assert "partition LLVM" in compile_app("first")
    assert "ready from cache" in compile_app("unchanged")
    assert (output / "first.json").read_bytes() == (output / "unchanged.json").read_bytes()
    header.unlink()
    assert "check types" in compile_app("missing-header")
    env["DEVELOPMENT_TEAM"] = "TESTTEAM01"
    assert "check types" in compile_app("other-team")
    with (app / "src/app.te").open("a") as source:
        source.write("\nfn invalid(\n")
    assert "ready from cache" not in compile_app("invalid", success=False)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="teyra-ios-progress-") as folder:
        compiler = str(Path(sys.argv[1]).resolve())
        check(compiler, Path(folder))
        cache_check(compiler, Path(folder))
    print("Live iOS phases, timer, dylib, header, HMR report and cache invalidation passed")
