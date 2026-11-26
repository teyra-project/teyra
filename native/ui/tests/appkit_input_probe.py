"""Run a short native macOS focus, keyboard, accessibility and IME probe."""
from pathlib import Path
import os,subprocess,sys,tempfile
root=Path(__file__).resolve().parents[1]
if sys.platform!='darwin':raise SystemExit('This integration probe requires macOS.')
library=Path(os.environ.get('TEYRA_UI_TEST_LIBRARY_DIR',root/'target'/'debug'))
if not (library/'libteyra_ui_native.dylib').is_file():raise SystemExit('Build the native service first.')
with tempfile.TemporaryDirectory(prefix='teyra-ui-input-') as temporary:
 probe=Path(temporary)/'probe'
 subprocess.run(['clang','-fobjc-arc','-fblocks','-Wall','-Wextra','-Werror','-framework','Cocoa',str(root/'tests/appkit_input_probe.m'),'-L',str(library),'-lteyra_ui_native','-Wl,-rpath,'+str(library),'-o',str(probe)],check=True,timeout=60)
 result=subprocess.run([str(probe)],capture_output=True,text=True,timeout=45)
 print(result.stdout,end='')
 if result.returncode or 'APPKIT_INPUT_IME_OK' not in result.stdout:
  print(result.stderr,end='',file=sys.stderr);raise SystemExit(result.returncode or 1)
