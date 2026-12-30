"""A compiler upgrade may rotate its own UI runtime, never a foreign file."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

APP = '''import { Column, Node } from "std/ui";
import { UIApplication } from "std/ui/application";

fn view(): Node => <Column />;

fn main(): int {
    let app = new UIApplication { title: "runtime publication", view: view };
    return app.start();
}
'''


def exercise(compiler, root):
    (root / "project.json").write_text(json.dumps({"type": "app", "entry": "main.te"}))
    (root / "main.te").write_text(APP)
    sdk = root / "runtime"
    app = root / "dist/main"
    library = app.parent / ("libteyra_ui_native.dylib" if sys.platform == "darwin"
                            else "libteyra_ui_native.so")
    env = dict(os.environ, TEYRA_BUILD_WORKER="off", TEYRA_UI_LIBRARY=str(sdk))

    def build(success=True):
        result = subprocess.run([compiler, "build", "--dev"], cwd=root, env=env,
                                capture_output=True, text=True, timeout=180)
        assert (result.returncode == 0) == success, result.stderr
        if success:
            assert library.read_bytes() == sdk.read_bytes()
        else:
            assert "native library" in result.stderr or "regular file" in result.stderr, result.stderr

    # Host runtimes are dynamically opened only when the app starts. Never
    # launch these fixtures. Distinct bytes are enough to test publication.
    sdk.write_bytes(b"runtime one")
    build()
    sdk.write_bytes(b"runtime two")
    build()
    program = app.read_bytes()
    receipt, = (root / ".teyra/build").glob("dev-*.receipt")
    previous = receipt.read_bytes()
    sdk.write_bytes(b"new runtime")
    for unusable in (b"broken", previous.replace(b"\n10\n", b"\n00\n", 1)):
        receipt.write_bytes(unusable)
        build(False)
        assert library.read_bytes() == b"runtime two"
        assert app.read_bytes() == program
    receipt.write_bytes(previous)
    app.write_bytes(b"another program")
    build(False)
    assert app.read_bytes() == b"another program"
    assert library.read_bytes() == b"runtime two"
    app.write_bytes(program)
    library.write_bytes(b"custom user library")
    build(False)
    assert library.read_bytes() == b"custom user library"
    library.unlink()
    personal = root / "original"
    personal.write_bytes(b"runtime two")
    library.symlink_to(personal)
    build(False)
    assert library.is_symlink() and personal.read_bytes() == b"runtime two"
    library.unlink()
    library.write_bytes(b"runtime two")
    build()
    build()
    print("verified UI runtime upgrade, receipts, destination and program identity")


if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.platform not in ("linux", "darwin"):
        sys.exit("usage on macOS or Linux: dev_ui_runtime_gate.py /path/to/teyra")
    with tempfile.TemporaryDirectory(prefix="teyra-runtime-") as tmp:
        exercise(Path(sys.argv[1]).resolve(strict=True), Path(tmp))
