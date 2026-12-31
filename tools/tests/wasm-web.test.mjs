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

function checkTypes(t, run, input) {
  const bin = executable(jco)
  const local = bin && join(dirname(bin), '..', 'typescript', 'lib', 'tsc.js')
  const tsc = process.env.TEYRA_TSC || (local && existsSync(local) ? local : executable('tsc'))
  return t.test('TypeScript preserves imports, results and callbacks', { skip: !tsc && 'set TEYRA_TSC' }, () => {
    const args = ['--strict', '--noEmit', '--target', 'ESNext', '--module', 'NodeNext', input]
    if (/\.[cm]?js$/i.test(tsc)) run(process.execPath, [tsc, ...args])
    else run(tsc, args)
  })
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
  await checkTypes(t, run, 'client.ts')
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

// The guest traps on an immediate result. Returning 42 requires actually
// suspending in waitable-set.wait and receiving the expected subtask event.
const waiting = `(component
  (import "twice" (func $twice async (param "n" u32) (result u32)))
  (type $task (func async (param "n" u32) (result u32)))
  (core module $heap (memory (export "m") 1))
  (core instance $heap (instantiate $heap))
  (alias core export $heap "m" (core memory $m))
  (core func $run (canon lower (func $twice) (memory $m) async))
  (core func $return (canon task.return (result u32)))
  (core func $new (canon waitable-set.new))
  (core func $join (canon waitable.join))
  (core func $wait (canon waitable-set.wait (memory $m)))
  (core func $free (canon waitable-set.drop))
  (core func $drop (canon subtask.drop))
  (core module $client
    (import "h" "m" (memory 1))
    (import "h" "run" (func $run (param i32 i32) (result i32)))
    (import "h" "return" (func $return (param i32)))
    (import "h" "new" (func $new (result i32)))
    (import "h" "join" (func $join (param i32 i32)))
    (import "h" "wait" (func $wait (param i32 i32) (result i32)))
    (import "h" "free" (func $free (param i32)))
    (import "h" "drop" (func $drop (param i32)))
    (func (export "start") (param i32) (result i32) (local $id i32) (local $set i32)
      local.get 0 i32.const 4 call $run local.tee $id i32.const 2 i32.eq if unreachable end
      local.get $id i32.const 4 i32.shr_u local.set $id
      local.get $id call $new local.tee $set call $join
      (loop $resume
        local.get $set i32.const 8 call $wait i32.const 1 i32.ne if unreachable end
        i32.const 8 i32.load local.get $id i32.ne if unreachable end
        i32.const 12 i32.load i32.const 2 i32.lt_u br_if $resume)
      i32.const 12 i32.load i32.const 2 i32.ne if unreachable end
      local.get $id i32.const 0 call $join
      local.get $set call $free
      local.get $id call $drop
      i32.const 4 i32.load i32.const 2 i32.add call $return i32.const 0)
    (func (export "resume") (param i32 i32 i32) (result i32) unreachable))
  (core instance $i (instantiate $client
    (with "h" (instance (export "m" (memory $m)) (export "run" (func $run))
      (export "return" (func $return)) (export "new" (func $new))
      (export "join" (func $join)) (export "wait" (func $wait))
      (export "free" (func $free)) (export "drop" (func $drop))))))
  (alias core export $i "resume" (core func $resume))
  (func (export "answer") (type $task) (canon lift (core func $i "start") async (callback $resume))))`

test('JSPI suspends only selected WIT calls and rejects unknown names and unsupported engines', async t => {
  const { file, write, run, build } = project(t)
  const flags = ['--async-import', 'twice', '--async-export', 'answer']
  const simple = build('delayed', readFileSync(fixture('consumer')), flags)
  const supportsJSPI = typeof WebAssembly.Suspending === 'function' && typeof WebAssembly.promising === 'function'
  if (!supportsJSPI) await assert.rejects(simple, /requires WebAssembly JSPI/)
  const other = build('mixed', `(component
  (import "twice" (func $twice (param "n" u32) (result u32)))
  (import "math" (instance $math (export "add-one" (func (param "n" u32) (result u32)))))
  (alias export $math "add-one" (func $inc))
  (core func $double (canon lower (func $twice)))
  (core func $add (canon lower (func $inc)))
  (core module $main
    (import "h" "double" (func $double (param i32) (result i32)))
    (import "h" "inc" (func $inc (param i32) (result i32)))
    (func (export "answer") (param i32) (result i32) local.get 0 call $double)
    (func (export "plus") (param i32) (result i32) local.get 0 call $inc)
    (func (export "plain") (param i32) (result i32) local.get 0))
  (core instance $i (instantiate $main
    (with "h" (instance (export "double" (func $double)) (export "inc" (func $add))))))
  (func (export "answer") (param "n" u32) (result u32) (canon lift (core func $i "answer")))
  (func (export "plain") (param "n" u32) (result u32) (canon lift (core func $i "plain")))
  (func $plus (param "n" u32) (result u32) (canon lift (core func $i "plus")))
  (instance $result (export "add-one" (func $plus)))
  (export "reply" (instance $result)))`, [
    ...flags, '--async-import', 'math#add-one', '--async-export', 'reply#add-one', '--sync',
  ])
  if (!supportsJSPI) await assert.rejects(other, /requires WebAssembly JSPI/)

  for (const [name, pattern] of [['missing', /unknown WIT export/], ['math#add-one', /unknown WIT export/]]) {
    assert.throws(() => run(cli, ['component', 'web', 'mixed.wasm', '--async-export', name, '-o', 'bad']), pattern)
  }
  assert.throws(() => run(cli, ['component', 'web', 'mixed.wasm', '--async-import', 'answer',
    '--async-export', 'answer', '-o', 'bad']), /unknown WIT import/)
  assert.equal(existsSync(file('bad')), false)
  run(process.execPath, ['--input-type=module', '-e', `
    import assert from 'node:assert/strict'
    Object.defineProperty(WebAssembly, 'Suspending', { value: undefined })
    await assert.rejects(import('./delayed/index.js'), /requires WebAssembly JSPI/)
    await assert.rejects(import('./mixed/index.js'), /requires WebAssembly JSPI/)
  `])

  await t.test('a delayed host import resolves before the guest continues',
    { skip: !supportsJSPI && 'requires WebAssembly JSPI' }, async t => {
      const original = globalThis.fetch
      t.after(() => { globalThis.fetch = original })
      globalThis.fetch = async url => new Response(readFileSync(url))
      const twice = { default: async n => {
        await new Promise(resolve => setImmediate(resolve))
        return n * 2
      } }
      const api = await (await simple).load({ twice })
      t.after(() => api._util.stop())
      const result = api.answer(20)
      assert.ok(result instanceof Promise)
      assert.equal(await result, 42)
      const blocked = await (await build('waiting', waiting, flags)).load({ twice })
      t.after(() => blocked._util.stop())
      assert.equal(await blocked.answer(20), 42)
      const mixed = (await other).instantiate(name => new WebAssembly.Module(readFileSync(file('mixed/' + name))),
        { twice, math: { addOne: async n => n + 1 } })
      t.after(() => mixed._util.stop())
      assert.equal(mixed.plain(9), 9)
      assert.equal(await mixed.answer(21), 42)
      const increment = mixed.reply.addOne(41)
      assert.ok(increment instanceof Promise)
      assert.equal(await increment, 42)
    })

  write('promises.ts', `import { load, instantiate, type ImportObject, type Root } from './delayed/index.js'
import { load as mixed, instantiate as sync } from './mixed/index.js'
const host: ImportObject = { twice: { default: async n => n * 2 } }
const guest: Root = await load(host)
const result: Promise<number> = guest.answer(20)
const module = new WebAssembly.Module(new Uint8Array())
const direct: Root = instantiate(() => module, host)
const imports = { ...host, math: { addOne: async (n: number) => n + 1 } }
const a: Promise<number> = sync(() => module, imports).reply.addOne(41)
const b: number = (await mixed(imports)).plain(9)
// @ts-expect-error a JSPI export returns a promise
const missingAwait: number = guest.answer(20)
// @ts-expect-error imported promises must resolve to the WIT type
await load({ twice: { default: async () => 'wrong' } })
// @ts-expect-error synchronous instantiation still requires an already compiled module
sync(async () => module, imports)
`)
  await checkTypes(t, run, 'promises.ts')
})
