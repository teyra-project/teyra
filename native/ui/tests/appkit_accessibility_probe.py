"""Run after building the native service on macOS; opens a temporary window."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
if sys.platform != "darwin":
    raise SystemExit("This integration probe requires macOS.")
library_dir = Path(os.environ.get("TEYRA_UI_TEST_LIBRARY_DIR", root / "target" / "debug"))
if not (library_dir / "libteyra_ui_native.dylib").is_file():
    raise SystemExit("Build the Teyra AppKit service first; see native/ui/README.md")
with tempfile.TemporaryDirectory(prefix="teyra-ui-appkit-") as temporary:
    probe = Path(temporary) / "probe"
    subprocess.run([
        "clang", "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-framework", "Cocoa",
        str(root / "tests" / "accessibility_probe.m"), "-L", str(library_dir),
        "-lteyra_ui_native", "-Wl,-rpath," + str(library_dir), "-o", str(probe),
    ], check=True, timeout=60)
    result = subprocess.run([str(probe)], capture_output=True, text=True, timeout=30)
    print(result.stdout, end="")
    if result.returncode or "APPKIT_ACCESSIBILITY_OK" not in result.stdout:
        print(result.stderr, file=sys.stderr, end="")
        raise SystemExit(result.returncode or 1)
