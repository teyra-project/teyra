"""End-to-end macOS probe: checked Veyra JSX, AppKit press and reactive callback."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

root=Path(__file__).resolve().parents[3]
sdk=root/"native"/"ui"
compiler=Path(os.environ.get("VEYRA_UI_TEST_COMPILER",root/"target"/"debug"/"veyra"))
library=Path(os.environ.get("VEYRA_UI_TEST_LIBRARY_DIR",sdk/"target"/"debug"))/"libveyra_ui_native.dylib"
if sys.platform!="darwin": raise SystemExit("This integration probe requires macOS.")
if not compiler.is_file() or not library.is_file(): raise SystemExit("Build the Veyra compiler and native UI service first.")
with tempfile.TemporaryDirectory(prefix="veyra-ui-end-to-end-") as temporary:
    folder=Path(temporary);inject=folder/"press.dylib";program=folder/"program";source=folder/"main.ve"
    shutil.copy2(sdk/"tests"/"veyra_button_probe.ve",source)
    subprocess.run(["clang","-fobjc-arc","-fblocks","-dynamiclib","-Wall","-Wextra","-Werror","-framework","Cocoa",str(sdk/"tests"/"appkit_inject_press.m"),"-o",str(inject)],check=True,timeout=60)
    subprocess.run([str(compiler),"build",str(source),"-o",str(program)],check=True,timeout=60,capture_output=True,text=True,env={**os.environ,"VEYRA_JSX_MACRO":str(source)})
    env=os.environ.copy();env["VEYRA_UI_LIBRARY"]=str(library);env["DYLD_INSERT_LIBRARIES"]=str(inject)
    result=subprocess.run([str(program)],env=env,capture_output=True,text=True,timeout=30)
    if result.returncode or result.stdout!="1\ntrue\n":
        print(result.stdout,end="");print(result.stderr,file=sys.stderr,end="");raise SystemExit(result.returncode or 1)
    print("VEYRA_APPKIT_BUTTON_OK")
