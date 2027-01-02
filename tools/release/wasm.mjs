// The native provider is loaded only on an application's explicit request.
// The other two executables are resolved as siblings of the actual compiler.
import { execFileSync } from 'node:child_process';
import { constants } from 'node:fs';
import { chmod, copyFile, lstat, readFile, realpath, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { checkBuildPaths } from './check-paths.mjs';

export const noticeFile = 'WASM-NOTICES.txt';

export function wasmKit(platform) {
  if (!/^(macos|linux)-(arm64|x64)$|^windows-x64$/.test(platform)) {
    throw new Error('Unsupported Wasm kit target');
  }
  const suffix = platform.startsWith('windows-') ? '.exe' : '';
  const host = suffix ? 'teyra_wasm_host.dll'
    : platform.startsWith('macos-') ? 'libteyra_wasm_host.dylib' : 'libteyra_wasm_host.so';
  return { host, runner: 'teyra-wasm-run' + suffix, generator: 'teyra-wit-bindgen' + suffix, tools: 'teyra-wasm-tools' + suffix };
}

export async function stageWasm(platform, kit, bin) {
  for (const file of [...Object.values(wasmKit(platform)), noticeFile]) {
    const from = path.join(kit, file);
    const fileInfo = await lstat(from);
    if (!fileInfo.isFile() || !fileInfo.size) throw new Error('Invalid Wasm companion ' + file);
    await checkBuildPaths(from);
    const target = path.join(bin, file);
    await copyFile(from, target, constants.COPYFILE_EXCL);
    if (file !== noticeFile) await chmod(target, 0o755);
  }
  const text = await readFile(path.join(bin, noticeFile), 'utf8');
  for (const name of ['wasmtime', 'wit-component', 'wasm-tools']) {
    if (!text.includes('\n' + name + ' ')) throw new Error('Missing distribution notice for ' + name);
  }
}

// Verify bytes after compression as well as before packaging. In particular
// the Windows ZIP must contain the DLL and runner under their final names.
export async function verifyWasmArchive(platform, archive, bin) {
  const tar = process.platform === 'win32' ? path.join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar';
  for (const name of [...Object.values(wasmKit(platform)), noticeFile]) {
    const expected = await readFile(path.join(bin, name));
    const actual = execFileSync(tar, ['-xOf', archive, 'bin/' + name], { maxBuffer: expected.length + 65536 });
    if (!actual.equals(expected)) throw new Error('Changed Wasm companion in archive: ' + name);
  }
}

// Exercise the exact CLI, helper, provider and SDK in the distribution. No
// PATH override, checkout-local host, WIT generator or WASI SDK is needed.
export async function smokeWasm(platform, compiler, cwd) {
  const env = { ...process.env, TEYRA_BUILD_WORKER: 'off' };
  for (const key of ['WASM_TOOLS', 'TEYRA_WIT_BINDGEN', 'TEYRA_WASM_PROVIDER', 'TEYRA_WASM_RUNNER',
    'TEYRA_STD_SOURCE_DIR', 'TEYRA_STD_BUNDLE', 'TEYRA_WASMTIME', 'WASI_SDK_PATH']) delete env[key];
  const run = (...args) => execFileSync(compiler, args, {
    cwd, env, stdio: ['ignore', 'pipe', 'inherit'], encoding: 'utf8', timeout: 180000,
  }).trim();
  const host = run('component', 'provider-path');
  const expected = path.join(path.dirname(await realpath(compiler)), wasmKit(platform).host);
  if (await realpath(host) !== await realpath(expected)) throw new Error('Incorrect packaged provider path');
  await writeFile(path.join(cwd, 'math.wit'), 'package release:math;\nworld demo { export twice: func(x: s32) -> s32; export done: func(); }\n');
  await writeFile(path.join(cwd, 'math.te'), 'export native fn twice(x: i32): i32 => x * 2;\nexport native fn done(): void {}\n');
  run('component', 'build', 'math.te', '--wit', 'math.wit', '--wasm-backend', 'direct', '-o', 'math.wasm');
  run('component', 'validate', 'math.wasm', '--wit', 'math.wit');
  if (run('component', 'run', 'math.wasm', '--invoke', 'twice(21)') !== '42') {
    throw new Error('Incorrect embedded component invocation');
  }
  if (run('component', 'run', 'math.wasm', '--invoke', 'done()') !== '()') {
    throw new Error('Incorrect WAVE output for an empty result');
  }
  run('component', 'bindings', 'math.wasm', '-o', 'generated.te');
  await writeFile(path.join(cwd, 'host.te'), [
    'import { Bindings } from "./generated";',
    'import { openWasmHost } from "std/interop/wasm/runtime";',
    'import { readBytes } from "std/fs";',
    'import { args } from "std/process";',
    'import { eprint } from "std/io";',
    'fn checkAnswer(): Result<i32, string> {',
    '    const input = args()?;',
    '    const host = unsafe openWasmHost(input[0])?;',
    '    defer { host.close(); }',
    '    const api = new Bindings { instance: host.load("math", readBytes("math.wasm")?)? };',
    '    return api.twice(i32(21));',
    '}',
    'fn main(): int {',
    '    return match checkAnswer() {',
    '        Ok(answer) => answer == 42 ? 0 : 1,',
    '        Err(error) => { eprint(error); 1 }',
    '    };',
    '}',
    '',
  ].join('\n'));
  run('run', 'host.te', '--memory-check', '--', host);
  console.log('Verified packaged Wasm build, WIT bindings and host on ' + platform);
}
