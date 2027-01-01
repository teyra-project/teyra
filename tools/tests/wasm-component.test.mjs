import { spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { copyFileSync, existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { pathToFileURL } from 'node:url'

const compiler = process.env.TEYRA || 'teyra'
const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
const invoke = (command, args, cwd, extra) =>
  spawnSync(command, args, { cwd, env: { ...env, ...extra }, encoding: 'utf8', timeout: 120000 })
const checked = result => {
  assert.equal(result.status, 0, result.error?.message ?? result.stderr + result.stdout)
  return result.stdout.trim()
}

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra WIT '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const write = (path, text) => writeFileSync(join(cwd, path), text + '\n')
  const execute = (...args) => invoke(compiler, ['component', ...args], cwd)
  const ok = (...args) => checked(execute(...args))
  const fail = (regex, ...args) => {
    const result = execute(...args)
    assert.equal(result.status, 1, result.stderr)
    assert.match(result.stderr, regex)
  }
  const answer = (file, call) => ok('run', file, '--invoke', call)
  return { cwd, write, ok, fail, answer }
}

const wit = 'package test:demo;\n' +
  'world provider { export twice: func(x: s32) -> s32; }\n' +
  'world client { import twice: func(x: s32) -> s32; export answer: func(x: s32) -> s32; }'
const provider = '@wasm(backend: "direct")\n' +
  '@wasmMemory(name: "data", initial: 1, maximum: 1)\n' +
  'import native fn put(p: i32, x: i32): void from "wasm/memory.data" as "store32";\n' +
  'import native fn get(p: i32): i32 from "wasm/memory.data" as "load32";\n' +
  'export native fn doubleValue(x: i32): i32 { unsafe put(0, x); return unsafe get(0) * 2; }'
const client = 'import native fn external(x: i32): i32 from "wasm/host" as "scale";\n' +
  'export native fn answer(x: i32): i32 => unsafe external(x);'

test('Teyra core modules, WIT contracts, explicit canonical names, component plug and WAC composition', t => {
  const { cwd, write, ok, fail, answer } = project(t)
  write('demo.wit', wit)
  write('provider.te', provider)
  write('client.te', client)
  checked(invoke(compiler, ['component', 'build', 'provider.te', '--wit', 'demo.wit', '--world', 'provider',
    '--export', 'doubleValue=twice', '-o', 'provider.wasm'], cwd, { TEYRA_CLANG: join(cwd, 'missing-clang') }))
  ok('build', 'client.te', '--wit', 'demo.wit', '--world', 'client', '--wasm-backend', 'direct',
     '--import', 'host.scale=twice', '-o', 'client.wasm')
  ok('validate', 'provider.wasm')
  ok('targets', 'client.wasm', '--wit', 'demo.wit', '--world', 'client')
  assert.match(ok('wit', 'client.wasm'), /import twice: func/)
  ok('wit', 'client.wasm', '--json', '-o', 'schema.json')
  const schema = JSON.parse(readFileSync(join(cwd, 'schema.json')))
  assert.equal(schema.worlds[0].exports.answer.function.result, 's32')
  assert.equal(answer('provider.wasm', 'twice(-4)'), '-8')
  ok('plug', 'client.wasm', '--plug', 'provider.wasm', '-o', 'app.wasm')
  assert.equal(answer('app.wasm', 'answer(21)'), '42')
  write('bundle.wac', 'package test:bundle;\nlet math = new test:provider {};\n' +
    'let app = new test:client { twice: math.twice };\nexport app.answer;')
  ok('compose', 'bundle.wac', '--dep', 'test:provider=provider.wasm', '--dep', 'test:client=client.wasm',
     '-o', 'composed.wasm')
  assert.equal(answer('composed.wasm', 'answer(19)'), '38')
  fail(/existing/, 'build', 'client.te', '--wit', 'demo.wit', '-o', 'app.wasm')
  fail(/(targets|failed|expected|export|import)/, 'targets', 'client.wasm', '--wit', 'demo.wit', '--world', 'provider')
  fail(/no source function/, 'build', 'client.te', '--wit', 'demo.wit', '--world', 'client',
       '--import', 'host.missing=twice', '--wasm-backend', 'direct', '-o', 'bad.wasm')
  assert.equal(existsSync(join(cwd, 'bad.wasm')), false)
  assert.equal(answer('app.wasm', 'answer(7)'), '14')
})

test('new wraps binary components, web emits typed bindings and accepts explicit JS imports', async t => {
  const { cwd, write, ok, fail } = project(t)
  write('demo.wit', wit)
  write('client.te', client)
  checked(invoke(compiler, ['build', 'client.te', '--lib', '--target', 'wasm32-unknown-unknown',
    '--wasm-backend', 'direct', '-o', 'client.core.wasm'], cwd))
  fail(/component/, 'validate', 'client.core.wasm')
  ok('new', 'client.core.wasm', '--wit', 'demo.wit', '--world', 'client',
     '--import', 'host.scale=twice', '-o', 'client.wasm')
  ok('web', 'client.wasm', '-o', 'web')
  fail(/existing/, 'web', 'client.wasm', '-o', 'web')
  write('web/package.json', '{"type":"module"}')
  assert.match(readFileSync(join(cwd, 'web/component.d.ts'), 'utf8'), /answer/)
  const { instantiate } = await import(pathToFileURL(join(cwd, 'web/index.js')).href)
  const api = await instantiate(name => WebAssembly.compile(readFileSync(join(cwd, 'web', name))), { twice: { default: x => x * 2 } })
  assert.equal(api.answer(7), 14)
  api._util?.stop()
  const wat = new URL('../../runtime/wasm-host/tests/echo.wat', import.meta.url)
  copyFileSync(wat, join(cwd, 'echo.wat'))
  checked(invoke(env.WASM_TOOLS || 'wasm-tools', ['parse', 'echo.wat', '-o', 'echo.wasm'], cwd))
  ok('web', 'echo.wasm', '--sync', '--multi-memory', '-o', 'sync')
  write('sync/package.json', '{"type":"module"}')
  const bindings = await import(pathToFileURL(join(cwd, 'sync/component.js')).href)
  const echo = bindings.instantiate(name => new WebAssembly.Module(readFileSync(join(cwd, 'sync', name))), {})
  assert.equal(echo.echo('Привет 🪐'), 'Привет 🪐')
  assert.equal(echo.numbers.id(18446744073709551615n), 18446744073709551615n)
  echo._util?.stop()
})

test('CLI rejects conflicting or unknown settings before running tools', t => {
  const { write, fail } = project(t)
  write('demo.wit', wit)
  write('client.te', client)
  fail(/expected WebAssembly backend/, 'build', 'client.te', '--wasm-backend', 'foo', '-o', 'bad.wasm')
  fail(/--wit/, 'build', 'client.te', '--world', 'client', '-o', 'bad.wasm')
  fail(/--wit/, 'build', 'client.te', '--wit', 'demo.wit', '--wasi-command', '-o', 'bad.wasm')
  fail(/invalid|unknown/, 'web', 'client.te', '--no-check', '-o', 'web')
  fail(/--plug/, 'plug', 'client.te', '-o', 'bad.wasm')
  fail(/invalid|unknown/, 'run', 'client.te', '--dir', '/')
})

const typed = [
  ['scalar', 'export native fn add(x:i32,y:i32):i32 => x+y;', [], 'add(19, 23)', '42'],
  ['record', 'export native fn add(x:i32,y:i32):i32 => x+y;', ['--record-input', 'add=left,right'],
    'add({left: 19, right: 23})', '42'],
  ['option', 'export native fn pick(present:bool,n:i32):i32 => present ? n : 99;', ['--option-input', 'pick'],
    'pick(none)', '99'],
  ['result', 'export native fn select(n:i32):Result<i32,i32>{ if n<0 {return Err(7);} return Ok(n); }',
    ['--result-output', 'select'], 'select(-1)', 'err(7)'],
  ['string', 'export native fn units(s:string):i32 => s.length;', ['--string-input', 'units'],
    'units("a🪐Ю")', '4'],
  ['string-cow', 'import { clone } from "std/memory";\n' +
    'export native fn edit(s:string):i32 { const before=clone(s); s[0]="Ю"; ' +
    'return before=="a🪐" && s=="Ю🪐" ? s.length : -1; }',
    ['--string-input', 'edit', '--wasm-backend', 'llvm'], 'edit("a🪐")', '3'],
  ['both', 'export native fn units(s:string):Result<i32,i32>{ if s.length==0 {return Err(7);} return Ok(s.length); }',
    ['--string-input', 'units', '--result-output', 'units'], 'units("🪐")', 'ok(2)'],
  ['wasi', 'fn main():int => 0;', ['--wasi-command'], '', '']
]
for (const [name, code, profile, call, expected] of typed) {
  test('inferred ' + name + ' component validates and executes', { skip: !env.WASI_SDK_PATH && 'needs WASI SDK' }, t => {
    const { write, ok, answer } = project(t)
    write('main.te', '@wasm(optimize: 1, stackBytes: 65536)\n' + code)
    const features = name === 'both' ? ['--wasm-features', 'none'] : []
    ok('build', 'main.te', ...profile, ...features, '--wasm-opt', '2', '--prod', '-o', 'main.wasm')
    ok('validate', 'main.wasm')
    assert.equal(call ? answer('main.wasm', call) : ok('run', 'main.wasm'), expected)
  })
}

test('a named interface lifts multi-memory core functions from either backend', t => {
  const { write, ok, answer } = project(t)
  write('interface.wit', 'package demo:math;\ninterface ops { twice: func(x: s32) -> s32; }\nworld lib { export ops; }')
  write('double.te', provider)
  for (const backend of ['direct', ...(env.WASI_SDK_PATH ? ['llvm'] : [])]) {
    const output = backend + '.wasm'
    ok('build', 'double.te', '--wit', 'interface.wit', '--export', 'doubleValue=demo:math/ops#twice',
       '--wasm-backend', backend, '-o', output)
    assert.match(ok('wit', output), /export demo:math\/ops/)
    assert.equal(answer(output, 'demo:math/ops.twice(21)'), '42')
  }
})

test('PIC libraries expose only public FFI and support both linking and guest dlopen',
     { skip: !env.WASI_SDK_PATH && 'needs WASI SDK' }, t => {
  const { cwd, write, ok, answer, fail } = project(t)
  const sdk = env.WASI_SDK_PATH
  write('provider.te', 'export native fn twice(n:i32):i32 => n * 2;')
  write('client.te', 'import native fn twice(n:i32):i32 from "wasm/env" as "twice";\n' +
                     'export native fn answer(n:i32):i32 => unsafe twice(n);')
  write('app.wit', 'package test:demo; world app { export answer: func(n: s32) -> s32; }')
  const tools = (...args) => checked(invoke(env.WASM_TOOLS || 'wasm-tools', args, cwd))
  ok('shared', 'provider.te', '--sdk', sdk, '--prod', '-o', 'provider.so')
  ok('shared', 'client.te', '--sdk', sdk, '--wasm-opt', '2', '--wit', 'app.wit', '-o', 'client.so')
  const providerText = tools('print', 'provider.so')
  assert.match(providerText, /dylink\.0/)
  assert.deepEqual(Array.from(providerText.matchAll(/\(export "([^"]+)"/g), match => match[1]), ['twice'])
  assert.doesNotMatch(providerText, /\.debug_|vf_406d/)
  fail(/LLVM/, 'shared', 'provider.te', '--wasm-backend', 'direct', '-o', 'wrong.so')
  ok('link', 'client.so', '--library', 'provider.so', '-o', 'static.wasm')
  assert.equal(answer('static.wasm', 'answer(21)'), '42')

  // A different language looks up a Teyra function by name at guest runtime.
  write('lookup.c', 'extern void *dlopen(const char *, int);\n' +
    'extern void *dlsym(void *, const char *);\nextern int dlclose(void *);\n' +
    'typedef int (*Op)(int);\nint answer(int x) {\n' +
    '  void *lib = dlopen("provider.so", 2);\n  if (!lib) return -1;\n' +
    '  Op f = (Op)dlsym(lib, "twice");\n  if (!f) return -2;\n' +
    '  int r = f(x);\n  dlclose(lib);\n  return r;\n}')
  checked(invoke(join(sdk, 'bin', 'clang'), ['--target=wasm32-unknown-unknown', '-fPIC', '-O2', '-nostdlib',
    '-Wl,--shared,--no-entry,--export=answer,--unresolved-symbols=import-dynamic', '-o', 'lookup.so', 'lookup.c'], cwd))
  tools('component', 'embed', 'app.wit', 'lookup.so', '-o', 'lookup-linked.so')
  ok('link', 'lookup-linked.so', '--dl-openable', 'provider.so=provider.so', '--libdl', '-o', 'dynamic.wasm')
  assert.equal(answer('dynamic.wasm', 'answer(19)'), '38')
  if (env.TEYRA_WASM_PROVIDER) {
    copyFileSync(new URL('../../compiler/tests/fixtures/wasm/embedded_link.te', import.meta.url), join(cwd, 'host.te'))
    checked(invoke(compiler, ['run', 'host.te', '--memory-check', '--', env.TEYRA_WASM_PROVIDER,
      'client.so', 'provider.so', 'lookup-linked.so'], cwd, { TEYRA_CLANG: undefined }))
  }
})

test('component run resumes an asynchronous export with explicit WASI selection', t => {
  const { cwd, ok, fail } = project(t)
  copyFileSync(new URL('../../runtime/wasm-host/tests/async.wat', import.meta.url), join(cwd, 'async.wat'))
  checked(invoke(env.WASM_TOOLS || 'wasm-tools', ['parse', 'async.wat', '-o', 'async.wasm'], cwd))
  ok('validate', 'async.wasm')
  for (const mode of ['none', 'p2', 'p3']) {
    assert.equal(ok('run', 'async.wasm', '--invoke', 'twice(21)', '--wasi', mode), '42')
  }
  fail(/--wasi/, 'run', 'async.wasm', '--wasi', 'unknown')
  fail(/duplicate/, 'run', 'async.wasm', '--wasi', 'p2', '--wasi', 'p3')
})
