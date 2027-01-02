import { spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { copyFileSync, existsSync, mkdtempSync, mkdirSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
const cli = env.TEYRA || 'teyra'
const tools = env.WASM_TOOLS || 'wasm-tools'
const example = name => fileURLToPath(new URL('../../compiler/tests/fixtures/wasm/' + name + '.te', import.meta.url))
const fixture = name => fileURLToPath(new URL('../../runtime/wasm-host/tests/' + name, import.meta.url))
const requiresTool = !env.TEYRA_WIT_BINDGEN && 'build runtime/wasm-host and set TEYRA_WIT_BINDGEN'
const requiresHost = requiresTool || (!env.TEYRA_WASM_PROVIDER && 'set TEYRA_WASM_PROVIDER')

function project(t) {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'bindings test ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const path = name => join(cwd, name)
  const read = name => readFileSync(path(name), 'utf8')
  const write = (name, body) => writeFileSync(path(name), body)
  const invoke = (cmd, args) => spawnSync(cmd, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
  const run = (cmd, ...args) => {
    const result = invoke(cmd, args)
    assert.equal(result.status, 0, result.error?.message ?? result.stderr + result.stdout)
    return result.stdout
  }
  const bindings = (...args) => run(cli, 'component', 'bindings', ...args)
  const reject = (...args) => {
    const result = invoke(cli, ['component', 'bindings', ...args])
    assert.equal(result.status, 1, result.error?.message ?? result.stderr + result.stdout)
  }
  return { read, write, path, run, bindings, reject }
}

test('WIT package, package directory, binary WIT and component generate the same host bindings',
  { skip: requiresHost }, t => {
  const { path, run, write, read, bindings, reject } = project(t)
  mkdirSync(path('wit'))
  write('wit/demo.wit', 'package demo:math;\nworld client {\n  import twice: func(x: s32) -> s32;\n  export answer: func(x: s32) -> s32;\n}\nworld other {}\n')
  write('client.wat', '(module (import "$root" "twice" (func $twice (param i32) (result i32)))\n' +
    '  (func (export "answer") (param i32) (result i32) local.get 0 call $twice))')
  run(tools, 'parse', 'client.wat', '-o', 'core.wasm')
  run(cli, 'component', 'new', 'core.wasm', '--wit', 'wit', '--world', 'client', '-o', 'client.wasm')
  run(tools, 'component', 'wit', 'wit', '--wasm', '-o', 'worlds.wasm')
  bindings('wit/demo.wit', '--world', 'client', '-o', 'call.te')
  const generated = read('call.te')
  assert.match(generated, /fn Bindings\.answer\(self: &Self, x: i32\): Result<i32, string>/)
  for (const file of ['wit', 'worlds.wasm']) {
    assert.equal(bindings(file, '--world', 'client'), generated)
  }
  assert.equal(bindings('client.wasm'), generated)
  reject('wit', '-o', 'ambiguous.te')
  reject('core.wasm', '-o', 'ambiguous.te')
  reject('client.wasm', '--world', 'missing', '-o', 'ambiguous.te')
  reject('wit', '--world', 'other', '-o', 'call.te')
  assert.equal(existsSync(path('ambiguous.te')), false)
  assert.equal(read('call.te'), generated)
  copyFileSync(example('typed_client'), path('client.te'))
  run(cli, 'run', 'client.te', '--memory-check', '--',
    realpathSync(env.TEYRA_WASM_PROVIDER), 'client.wasm', 'wit/demo.wit', 'call.te')
})

test('independent bindings exercise the canonical ABI, borrowed and owned resources, async callbacks and readers',
  { skip: requiresHost }, t => {
  const { path, run, bindings } = project(t)
  for (const [source, module] of [['tickets', 'tickets'], ['shapes', 'shapes'], ['async', 'messages'], ['packets', 'packets'], ['wait-for-number', 'consumer'], ['ticket-client', 'ticket-client']]) {
    run(tools, 'parse', fixture(source + '.wat'), '-o', module + '.wasm')
    bindings(module + '.wasm', '-o', module + '.te')
  }
  copyFileSync(example('typed_components'), path('typed.te'))
  run(cli, 'run', 'typed.te', '--memory-check', '--',
    realpathSync(env.TEYRA_WASM_PROVIDER), 'tickets.wasm', 'shapes.wasm', 'messages.wasm', 'packets.wasm', 'consumer.wasm', 'ticket-client.wasm')
})

test('generated host resources cross the callback ABI and release exactly once',
  { skip: requiresHost }, t => {
  const { path, run, bindings } = project(t)
  run(tools, 'parse', fixture('ticket-client.wat'), '-o', 'tickets.wasm')
  bindings('tickets.wasm', '-o', 'tickets.te')
  copyFileSync(example('host_resources'), path('app.te'))
  run(cli, 'run', 'app.te', '--memory-check', '--', realpathSync(env.TEYRA_WASM_PROVIDER), 'tickets.wasm')
})

test('generated codecs preserve nested cases, wide integers and non-finite floats',
  { skip: requiresTool }, t => {
  const { write, run, bindings } = project(t)
  const source = bindings(fixture('all-types.wit'))
  write('all.te', source + '\n' + readFileSync(fixture('all-types.te.inc'), 'utf8'))
  run(cli, 'run', 'all.te', '--memory-check')
})
