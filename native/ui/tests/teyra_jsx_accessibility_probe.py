"""Exercise Teyra, reactive TextEditor and native macOS keyboard/IME together."""
from pathlib import Path
import os,shutil,subprocess,sys,tempfile
root=Path(__file__).resolve().parents[3];sdk=root/'native/ui';compiler=Path(os.environ.get('TEYRA_UI_TEST_COMPILER',root/'bin/teyra-jsx'))
sdkdir=Path(os.environ.get('TEYRA_UI_TEST_LIBRARY_DIR',sdk/'target/debug'));library=sdkdir/'libteyra_ui_native.dylib'
if sys.platform!='darwin' or not library.is_file() or not compiler.is_file():raise SystemExit('Build the macOS service and Teyra first.')
with tempfile.TemporaryDirectory(prefix='teyra-ui-input-language-') as temporary:
 folder=Path(temporary);tools=folder/'tools';out=folder/'релок';tools.mkdir();out.mkdir()
 packaged=tools/'teyra';shutil.copy2(compiler,packaged);shutil.copy2(library,tools/library.name)
 source=folder/'main.te';shutil.copy2(sdk/'tests/teyra_jsx_accessibility_probe.te',source)
 program=out/'program';inject=folder/'inject.dylib'
 subprocess.run(['clang','-fobjc-arc','-fblocks','-dynamiclib','-Wall','-Wextra','-Werror','-framework','Cocoa',str(sdk/'tests/appkit_inject_jsx_accessibility.m'),'-o',str(inject)],check=True,timeout=60)
 env=os.environ.copy();env.pop('TEYRA_UI_LIBRARY',None);env['TEYRA_JSX_MACRO']=str(source)
 built=subprocess.run([str(packaged),'build',str(source),'-o',str(program)],capture_output=True,text=True,env=env,timeout=90)
 if built.returncode:raise SystemExit(f'build failed: {built.stdout} {built.stderr}')
 if (out/library.name).read_bytes()!=library.read_bytes():raise SystemExit('bundled service differs')
 env['DYLD_INSERT_LIBRARIES']=str(inject)
 result=subprocess.run([str(program)],capture_output=True,text=True,env=env,timeout=40)
 if result.returncode or result.stdout!='true\n':raise SystemExit(f'program failed: {result.returncode} {result.stdout} {result.stderr}')
 print('TEYRA_APPKIT_JSX_ACCESSIBILITY_OK')
