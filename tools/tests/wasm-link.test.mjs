import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const sdk = process.env.WASI_SDK_PATH

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra link '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  const file = name => join(cwd, name)
  const write = (name, source) => writeFileSync(file(name), source + '\n')
  const run = (cmd, args, settings = env) =>
    spawnSync(cmd, args, { cwd, env: settings, encoding: 'utf8', timeout: 120000 })
  const ok = (...args) => {
    const p = run(...args)
    assert.equal(p.status, 0, p.error?.message ?? p.stdout + p.stderr)
    return p.stdout.trim()
  }
  const component = (...args) => ok(cli, ['component', ...args])
  const reject = (pattern, ...args) => {
    const p = run(cli, ['component', 'link', 'client.so', ...args, '-o', 'bad.wasm'])
    assert.equal(p.status, 1, p.error?.message ?? p.stdout + p.stderr)
    assert.doesNotMatch(p.stderr, /panicked|backtrace/)
    assert.match(p.stderr, pattern)
    assert.ok(!existsSync(file('bad.wasm')))
  }
  return { file, write, env, ok, component, reject }
}

test('link rejects ambiguous guest names, missing libdl and invalid stack sizes before running tools', t => {
  const { write, env, reject, file } = project(t)
  env.WASM_TOOLS = file('missing-tool')
  write('client.so', '')
  write('other.so', '')
  reject(/duplicate.*client\.so/, '--library', 'client.so=other.so')
  reject(/duplicate.*other\.so/, '--library', 'other.so', '--dl-openable', 'other.so=client.so', '--libdl')
  reject(/duplicate.*client\.so/, '--adapt', 'client.so=other.so')
  reject(/libdl\.so.*reserved/, '--libdl', '--library', 'libdl.so=other.so')
  reject(/--dl-openable requires --libdl/, '--dl-openable', 'other.so')
  reject(/duplicate --libdl/, '--libdl', '--libdl')
  for (const bytes of ['0', '17', 'x', '16777232']) reject(/--stack-size/, '--stack-size', bytes)
  reject(/duplicate --stack-size/, '--stack-size', '32', '--stack-size', '64')
})

test('PIC imports resolve by name and ABI, guest dlopen sees only the selected alias', {
  skip: !sdk && 'needs WASI SDK'
}, t => {
  const { file, write, env, ok, component, reject } = project(t)
  // Exercise paths such as macOS /var -> /private/var without weakening reads of final files.
  if (process.platform !== 'win32') {
    mkdirSync(file('real-tmp/session'), { recursive: true })
    symlinkSync(file('real-tmp'), file('tmp'), 'dir')
    env.TMPDIR = file('tmp/session')
  }
  delete env.TEYRA_CLANG
  write('app.wit', 'package test:demo; world app { export answer: func(n: s32) -> s32; }')
  write('client.te', 'import native fn twice(n:i32):i32 from "wasm/env" as "twice";\n' +
    'export native fn answer(n:i32):i32 => unsafe twice(n);')
  write('provider.te', 'export native fn twice(n:i32):i32 => n * 2;')
  write('wrong.te', 'export native fn twice(n:i64):i64 => n * 2;')
  for (const name of ['provider', 'wrong']) component('shared', name + '.te', '--prod', '-o', name + '.so')
  component('shared', 'client.te', '--wit', 'app.wit', '-o', 'client.so')
  reject(/twice/)
  reject(/twice/, '--library', 'wrong.so')
  component('link', 'client.so', '--library', 'math.so=provider.so', '--stack-size', '65536', '-o', 'app.wasm')
  component('wit', 'app.wasm', '-o', 'app-output.wit')
  assert.match(readFileSync(file('app-output.wit'), 'utf8'), /export answer/)
  const invoke = (path, n) => component('run', path, '--wasi', 'none', '--invoke', 'answer(' + n + ')')
  assert.equal(invoke('app.wasm', 21), '42')

  write('lookup.c', `extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern int dlclose(void *);
typedef int (*Op)(int);

int answer(int n) {
    void *lib = dlopen(n == 0 ? "secret.so" : "math.so", 2);
    if (!lib) return -1;
    Op fn = (Op)dlsym(lib, n == 1 ? "other" : "twice");
    int result = fn ? fn(n) : -2;
    dlclose(lib);
    return result;
}`)
  const clang = join(sdk, 'bin', process.platform === 'win32' ? 'clang.exe' : 'clang')
  ok(clang, ['--target=wasm32-unknown-unknown', '-fPIC', '-O2', '-nostdlib',
    '-Wl,--shared,--no-entry,--export=answer,--unresolved-symbols=import-dynamic', '-o', 'entry.so', 'lookup.c'])
  ok(env.WASM_TOOLS || 'wasm-tools', ['component', 'embed', 'app.wit', 'entry.so', '-o', 'lookup.so'])
  copyFileSync(file('provider.so'), file('secret.so'))
  component('link', 'lookup.so', '--dl-openable', 'math.so=provider.so', '--libdl', '-o', 'lookup.wasm')
  for (const [n, result] of [[0, '-1'], [1, '-2'], [21, '42']]) {
    assert.equal(invoke('lookup.wasm', n), result)
  }
  if (env.TEYRA_WASM_PROVIDER) {
    copyFileSync(new URL('./fixtures/wasm-shared-link.te', import.meta.url), file('host.te'))
    ok(cli, ['run', 'host.te', '--memory-check', '--', env.TEYRA_WASM_PROVIDER])
  }
})
