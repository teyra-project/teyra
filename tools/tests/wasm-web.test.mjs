import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { basename, delimiter, dirname, join } from 'node:path'
import test from 'node:test'
import { pathToFileURL } from 'node:url'

const cli = process.env.TEYRA || 'teyra'
const tools = process.env.WASM_TOOLS || 'wasm-tools'
const fixture = name => new URL('../../runtime/wasm-host/tests/' + name + '.wat', import.meta.url)
const jco = process.env.TEYRA_JCO || 'jco'
const executable = name => existsSync(name) ? name :
  (process.env.PATH || '').split(delimiter).map(d => join(d, name)).find(existsSync)

function project(t) {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'teyra web ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const file = name => join(cwd, name)
  const write = (name, value) => writeFileSync(file(name), value)
  write('package.json', '{"type":"module"}')
  const run = (program, args, extra = {}) => {
    const r = spawnSync(program, args, { cwd, env: { ...process.env, ...extra }, encoding: 'utf8', timeout: 120000 })
    assert.equal(r.status, 0, r.error?.message ?? r.stdout + r.stderr)
  }
  const build = (name, wat, flags = [], extra = {}) => {
    write(name + '.wat', wat)
    const input = name + '.wasm'
    run(tools, ['parse', name + '.wat', '-o', input])
    run(cli, ['component', 'web', input, ...flags, '-o', name], extra)
    return import(pathToFileURL(file(name + '/index.js')).href)
  }
  return { file, write, run, build }
}

const counter = `(component
  (core module $store
    (memory $first (export "first") 1)
    (memory $second (export "second") 1)
    (func (export "bump") (param i32) (result i32)
      i32.const 0 local.get 0 i32.store $first
      i32.const 0 i32.const 0 i32.load $second
      i32.const 0 i32.load $first i32.add i32.store $second
      i32.const 0 i32.load $second))
  (core instance $i (instantiate $store))
  (func (export "bump") (param "n" u32) (result u32)
    (canon lift (core func $i "bump"))))`

test('browser load reuses compiled modules and isolates imports, instances and memories', async t => {
  const { file, write, run, build } = project(t)
  const seen = []
  const original = globalThis.fetch
  t.after(() => { globalThis.fetch = original })
  globalThis.fetch = async (url, options) => {
    assert.equal(options.mode, 'same-origin')
    assert.equal(options.redirect, 'error')
    assert.ok(url.href.startsWith(pathToFileURL(file('.')).href + '/'))
    seen.push(url.href)
    if (seen.length === 1) return new Response(null, { status: 503 })
    const mime = url.href.includes('/counter/') ? 'application/octet-stream' : 'application/wasm'
    return new Response(readFileSync(url), { headers: { 'content-type': mime } })
  }

  const consumer = await build('consumer', readFileSync(fixture('consumer')))
  const bind = factor => ({ twice: { default: n => n * factor } })
  const modules = []
  const construct = (module, imports) => {
    modules.push(module)
    return new WebAssembly.Instance(module, imports)
  }
  await assert.rejects(consumer.load(bind(2)), /503/)
  const [a, b] = await Promise.all([consumer.load(bind(2), construct), consumer.load(bind(3), construct)])
  assert.equal(seen.length, 2)
  assert.equal(modules.length, 2)
  assert.equal(modules[0], modules[1])
  assert.equal(a.answer(20), 42)
  a._util.stop()
  assert.equal(b.answer(20), 62)
  b._util.stop()

  const sync = await build('counter', counter, ['--sync', '--multi-memory'])
  const core = []
  const instantiate = (module, imports) => {
    const instance = new WebAssembly.Instance(module, imports)
    core.push(instance.exports)
    return instance
  }
  const resolve = name => new WebAssembly.Module(readFileSync(file('counter/' + name)))
  const direct = sync.instantiate(resolve, {}, instantiate)
  assert.equal(direct.bump(2), 2)
  assert.throws(() => sync.instantiate(async () => {}, {}), /compiled WebAssembly.Module/)
  assert.throws(() => sync.instantiate(resolve, {}, async () => {}), /synchronous instantiateCore/)
  assert.equal(seen.length, 2)
  const loaded = await sync.load(undefined, instantiate)
  assert.equal(direct.bump(3), 5)
  assert.equal(loaded.bump(9), 9)
  assert.ok(core[0].first instanceof WebAssembly.Memory)
  assert.notEqual(core[0].first, core[0].second)
  assert.notEqual(core[0].second, core[1].second)
  direct._util.stop()
  loaded._util.stop()

  const source = readFileSync(fixture('async-client'), 'utf8')
  for (const offset of [0, 8]) {
    const wat = source.replace('i32.const 0 i32.load', 'i32.const ' + offset + ' i32.load')
      .replace('i32.const 0 call $run', 'i32.const ' + offset + ' call $run')
    const entry = await build(offset ? 'nonzero' : 'async-client', wat, offset ? ['--sync'] : [])
    const twice = async n => {
      await new Promise(resolve => setImmediate(resolve))
      return n * 2
    }
    const guest = await entry.load({ twice: { default: twice } })
    try {
      assert.equal(await guest.answer(20), 42, 'async return offset ' + offset)
    } finally {
      guest._util.stop()
    }
  }

  const bin = executable(jco)
  const local = bin && join(dirname(bin), '..', 'typescript', 'lib', 'tsc.js')
  const tsc = process.env.TEYRA_TSC || (local && existsSync(local) ? local : executable('tsc'))
  await t.test('TypeScript preserves imports, results and synchronous callbacks', { skip: !tsc && 'set TEYRA_TSC' }, () => {
    write('client.ts', `import { load, instantiate, type ImportObject, type Root } from './consumer/index.js'
import { load as loadCounter, instantiate as sync } from './counter/index.js'
import { load as loadAsync } from './async-client/index.js'

const imports: ImportObject = { twice: { default: n => n * 2 } }
const api: Root = await load(imports)
const n: number = api.answer(20)
const counterValue: number = (await loadCounter()).bump(4)
const promise: Promise<number> = (await loadAsync({ twice: { default: async x => x * 2 } })).answer(20)
const module = new WebAssembly.Module(new Uint8Array())
const manual: Root = instantiate(() => module, imports)
const immediate: number = sync(() => module, {}).bump(7)
await load(imports, async (m, im) => new WebAssembly.Instance(m, im))
await loadCounter(undefined, (m, im) => new WebAssembly.Instance(m, im))

// @ts-expect-error the imported twice function is required
await load()
// @ts-expect-error the import must return a numeric value
await load({ twice: { default: () => 'wrong' } })
// @ts-expect-error --sync needs an already compiled module
sync(async () => module, {})
// @ts-expect-error --sync returns an instance immediately
const pending: Promise<unknown> = sync(() => module, {})
// @ts-expect-error --sync must instantiate synchronously
await loadCounter(undefined, async (m, im) => new WebAssembly.Instance(m, im))
`)
    const args = ['--strict', '--noEmit', '--target', 'ESNext', '--module', 'NodeNext', 'client.ts']
    if (/\.[cm]?js$/i.test(tsc)) run(process.execPath, [tsc, ...args])
    else run(tsc, args)
  })
})

test('the zero-offset fix leaves copied examples and ambiguous declarations untouched', async t => {
  const bin = executable(jco)
  let parser
  try {
    parser = createRequire(realpathSync(bin)).resolve('typescript-compiler-api')
  } catch (error) {
    if (error.code !== 'MODULE_NOT_FOUND') throw error
    return t.skip('installed jco does not bundle the 1.44.0 parser')
  }
  const { file, write, build } = project(t)
  // Simulate transpiler output in a private directory using the actual parser.
  mkdirSync(file('shim/dist'), { recursive: true })
  mkdirSync(file('shim/node_modules/typescript-compiler-api'), { recursive: true })
  write('shim/package.json', JSON.stringify({ name: '@bytecodealliance/jco', version: '1.44.0', type: 'commonjs' }))
  write('shim/node_modules/typescript-compiler-api/index.js', 'module.exports = require(' + JSON.stringify(parser) + ')')
  write('shim/dist/jco.js', [
    "const fs = require('node:fs'), path = require('node:path')",
    "const folder = process.argv[process.argv.indexOf('-o') + 1]",
    "fs.copyFileSync(path.join(__dirname, 'source.js'), path.join(folder, 'component.js'))",
    "fs.writeFileSync(path.join(folder, 'component.d.ts'), 'export declare function instantiate(): unknown;')",
  ].join('\n'))
  const guard = 'if (ready && (this.isAsync || callMetadata.funcTypeIsAsync) && callMetadata.resultPtr && memory) {\n' +
    '  const { resultPtr, realloc } = callMetadata;\n  const lowers = callMetadata.lowers;\n}'
  const body = 'const Host = class AsyncSubtask { onResolve(value) { ' + guard + ' } };\n'
  const data = 'export const copy = ' + JSON.stringify('🪐 ' + body) + ';\n' +
    'export const template = `' + body + '`;\n' +
    '/* ' + body + ' */\n' +
    'function unrelated() { ' + guard + ' }\n'
  const tail = 'export function instantiate() { return {} }\n'
  for (const [name, code, expected] of [
    ['unique', body, body.replace('resultPtr &&', 'resultPtr != null &&')],
    ['ambiguous', body + body.replace('const Host', 'const Other')],
  ]) {
    write('shim/dist/source.js', data + code + tail)
    await build(name, counter, [], { TEYRA_JCO: file('shim/dist/jco.js') })
    assert.equal(readFileSync(file(name + '/component.js'), 'utf8'), data + (expected ?? code) + tail)
  }
})

test('production browser assets omit source paths in plain text and encoded LLVM symbols', {
  skip: !process.env.TEYRA_CLANG && !process.env.WASI_SDK_PATH && 'set WASI_SDK_PATH or TEYRA_CLANG for LLVM',
}, t => {
  const { file, write, run } = project(t)
  // Recursion at -O0 keeps a private function and its source-qualified name
  // alive until the final link. Exercise release stripping independently of DCE.
  write('module.te', 'fn sum(n:i32):i32 { if n<1 { return 0; } return sum(n - 1)+n; }\n' +
    'export native fn total(n:i32):i32 => sum(n);')
  write('math.wit', 'package sample:math;\nworld lib { export total: func(n: s32) -> s32; }')
  run(cli, ['component', 'build', 'module.te', '--wit', 'math.wit', '--world', 'lib', '--wasm-backend', 'llvm',
    '--prod', '--wasm-opt', '0', '-o', 'module.wasm'])
  run(cli, ['component', 'web', 'module.wasm', '-o', 'web'])
  const assets = readdirSync(file('web'), { withFileTypes: true }).filter(f => f.isFile()).map(f => join('web', f.name))
  assert.ok(assets.some(name => name.endsWith('.core.wasm')))
  // The temporary directory's random basename survives path canonicalization.
  const marker = basename(file('.'))
  const leaks = []
  for (const asset of ['module.wasm', ...assets]) {
    const bytes = readFileSync(file(asset))
    if (bytes.includes(marker)) leaks.push(asset + ' contains a source path')
    if (bytes.includes(Buffer.from(marker, 'utf16le'))) leaks.push(asset + ' contains a UTF-16 path')
    for (const [, hex] of bytes.toString('latin1').matchAll(/vf_([0-9a-f]+)/gi)) {
      if (!Buffer.from(hex, 'hex').includes(marker)) continue
      leaks.push(asset + ' contains a path in an LLVM symbol')
      break
    }
  }
  assert.deepEqual(leaks, [])
})
