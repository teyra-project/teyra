"""Build the debug native service first. This opens a short-lived macOS window."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root=Path(__file__).resolve().parents[1]
if sys.platform!="darwin": raise SystemExit("This integration probe requires macOS.")
library=Path(os.environ.get("VEYRA_UI_TEST_LIBRARY_DIR",root/"target"/"debug"))
if not (library/"libveyra_ui_native.dylib").is_file(): raise SystemExit("Build the Veyra AppKit service first; see native/ui/README.md")
identity=subprocess.run(["otool","-D",str(library/"libveyra_ui_native.dylib")],check=True,capture_output=True,text=True,timeout=10).stdout.splitlines()
if len(identity)<2 or identity[1]!="@rpath/libveyra_ui_native.dylib": raise SystemExit("The native service has a nonportable install name")
with tempfile.TemporaryDirectory(prefix="veyra-ui-controls-") as temporary:
    probe=Path(temporary)/"probe"
    subprocess.run(["clang","-fobjc-arc","-Wall","-Wextra","-Werror","-framework","Cocoa",str(root/"tests"/"appkit_controls_probe.m"),"-L",str(library),"-lveyra_ui_native","-Wl,-rpath,"+str(library),"-o",str(probe)],check=True,timeout=60)
    result=subprocess.run([str(probe)],capture_output=True,text=True,timeout=30)
    print(result.stdout,end="")
    if result.returncode or "APPKIT_BUTTON_ACTION_OK" not in result.stdout:
        print(result.stderr,file=sys.stderr,end="")
        raise SystemExit(result.returncode or 1)
