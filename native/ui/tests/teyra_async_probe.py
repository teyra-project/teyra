"""Run a timed reactive update in async main and verify it through AppKit."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
root=Path(__file__).resolve().parents[3];sdk=root/"native"/"ui";compiler=Path(os.environ.get("TEYRA_UI_TEST_COMPILER",root/"target"/"debug"/"teyra"))
sdkdir=Path(os.environ.get("TEYRA_UI_TEST_LIBRARY_DIR",sdk/"target"/"debug"));library=sdkdir/"libteyra_ui_native.dylib"
if sys.platform!="darwin":raise SystemExit("This integration probe requires macOS.")
if not compiler.is_file() or not library.is_file():raise SystemExit("Build the Teyra compiler and native UI service first.")
with tempfile.TemporaryDirectory(prefix="teyra-ui-async-") as temporary:
 folder=Path(temporary);source=folder/"main.te";program=folder/"program";inject=folder/"close.dylib"
 shutil.copy2(sdk/"tests"/"teyra_async_probe.te",source)
 subprocess.run(["clang","-fobjc-arc","-fblocks","-dynamiclib","-Wall","-Wextra","-Werror","-framework","Cocoa",str(sdk/"tests"/"appkit_inject_async_close.m"),"-o",str(inject)],check=True,timeout=60)
 subprocess.run([str(compiler),"build",str(source),"-o",str(program)],check=True,timeout=60,capture_output=True,text=True,env={**os.environ,"TEYRA_JSX_MACRO":str(source)})
 env=os.environ.copy();env["TEYRA_UI_LIBRARY"]=str(library);env["DYLD_INSERT_LIBRARIES"]=str(inject)
 result=subprocess.run([str(program)],env=env,capture_output=True,text=True,timeout=30)
 if result.returncode or result.stdout!="native context\n1\ntrue\n":
  print(result.stdout,end="");print(result.stderr,file=sys.stderr,end="");raise SystemExit(result.returncode or 1)
 print("TEYRA_ASYNC_UI_OK")
