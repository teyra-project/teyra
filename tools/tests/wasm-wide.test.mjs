import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

function project(t, backend) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra wide WIT '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0', HOME: cwd }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'missing-clang')
  const flags = ['--prod', '--wasm-backend', backend]
  const write = (path, text) => writeFileSync(join(cwd, path), text + '\n')
  const run = (...args) => spawnSync(env.TEYRA || 'teyra', args, {
    cwd, env, encoding: 'utf8', timeout: 90000
  })
  const ok = (...args) => {
    const p = run(...args)
    assert.equal(p.status, 0, p.error?.message ?? p.stdout + p.stderr)
    return p.stdout.trim()
  }
  const core = (name, filename, ...extra) => {
    ok('build', name + '.te', '--lib', '--target', 'wasm32-unknown-unknown', ...flags, ...extra, '-o', filename)
    return new WebAssembly.Module(readFileSync(join(cwd, filename)))
  }
  const build = (name, ...args) => ok('component', 'build', name + '.te', '--wit', 'world.wit',
    ...flags, ...args, '-o', name + '.wasm')
  const reject = (reason, ...args) => {
    const p = run('component', ...args, '--wit', 'world.wit', '-o', 'invalid.wasm')
    assert.equal(p.status, 1, p.error?.message ?? p.stdout + p.stderr)
    assert.match(p.stdout + p.stderr, reason)
    assert.equal(existsSync(join(cwd, 'invalid.wasm')), false)
  }
  const plug = () => ok('component', 'plug', 'client.wasm', '--plug', 'provider.wasm', '-o', 'app.wasm')
  const invoke = (name, expr) => ok('component', 'run', name + '.wasm', '--invoke', expr)
  return { write, flags, core, build, reject, plug, invoke }
}

const signature = n => Array.from({ length: n }, (_, i) => 'a' + i + ': u32').join(', ')
const values = n => Array.from({ length: n }, (_, i) => i + 1)
const pointerWit = 'package example:manual; world api { export sum: func(' + signature(17) + ') -> u32; }'
const pointerSource = 'export native fn cabi_realloc(old:u32, n:u32, align:u32, size:u32):u32 => u32(4096);\n' +
  'export native fn sum(ptr:u32):u32 => u32(42);'
const resultWit = 'package example:manual; world client { import pair: func(' + signature(16) +
  ') -> tuple<u32, u32>; export ask: func(ptr: u32); }'
const resultSource = 'import native fn pair(' + signature(16) + ', ptr: u32): void from "wasm/host";\n' +
  'export native fn ask(ptr:u32): void => unsafe pair(' + values(16).join(', ') + ', ptr);'

const fields = [
  ['bool', 'true'], ['s64', '-11'], ['s8', '-8'], ['f32', '3.5'], ['u16', '50000'],
  ['u8', '255'], ['f64', '-4.25'], ['s16', '-17'], ['u64', '90'], ['s32', '-45'],
  ['bool', 'false'], ['u32', '12'], ['f32', '0.25'], ['s8', '-27'], ['u16', '61441'],
  ['f64', '156.5'], ['u8', '231']
]
const teType = type => type.replace(/^s/, 'i')
const params = fields.map(([type], i) => 'a' + i + ': ' + teType(type)).join(', ')
const witParams = fields.map(([type], i) => 'a' + i + ': ' + (type === 's8' ? 'tiny' : type)).join(', ')
const args = fields.map(([type, value]) => type === 'bool' ? value : teType(type) + '(' + value + ')')
const expression = args.map((arg, i) => 'a' + i + ' == ' + arg).join(' && ')
const mixedWit = 'package example:wide@1.2.3;\n' +
  'interface ops { type tiny = s8; blend: func(' + witParams + ') -> tiny; }\n' +
  'world provider { export ops; }\n' +
  'world client { import ops; export answer: func() -> s32; }'
const mixedProvider = 'export native fn localBlend(' + params + '): i8 => ' + expression + ' ? i8(-7) : i8(0);'
const mixedClient = 'import native fn foreignBlend(' + params + '): i8 from "wasm/host" as "blend";\n' +
  'export native fn answer(): i32 { const result = unsafe foreignBlend(' + args.join(', ') + '); return i32(result); }'

const widths = [['flat', 16], ['sum', 17], ['large', 64]]
function weighted(n) {
  const terms = values(n).map(i => 'a' + (i - 1) + ' * u32(' + i + ')')
  const groups = []
  while (terms.length) groups.push('(' + terms.splice(0, 8).join(' + ') + ')')
  return groups.join(' + ')
}
const expected = n => values(n).reduce((sum, i) => sum + i * i, 0)
const methods = widths.map(([name, n]) => name + ': func(' + signature(n) + ') -> u32;')
methods.push('notify: func(' + signature(17) + ');')
const world = 'package example:wide;\nworld provider { export ' + methods.join('\nexport ') +
  ' }\nworld client { import ' + methods.join('\nimport ') + ' export answer: func() -> u32; }'
const provider = widths.map(([name, n]) =>
  'export native fn ' + name + '(' + signature(n) + '): u32 => ' + weighted(n) + ';').join('\n') +
  '\nexport native fn notify(' + signature(17) + '): void {}'
const client = widths.map(([name, n]) =>
  'import native fn ' + name + '(' + signature(n) + '): u32 from "wasm/host";').join('\n') +
  '\nimport native fn notify(' + signature(17) + '): void from "wasm/host";\n' +
  'export native fn answer(): u32 {\n' +
  '  unsafe notify(' + values(17).join(', ') + ');\n' +
  widths.map(([name, n]) => '  const v' + n + ' = unsafe ' + name + '(' + values(n).join(', ') + ');').join('\n') +
  '\n  return v16 + v17 + v64;\n}'

for (const backend of ['llvm', 'direct']) {
  test(backend + ' keeps raw scalar arity and packs WIT parameters after lane 16 in both directions', t => {
    const { write, core, build, reject, plug, invoke } = project(t, backend)
    write('world.wit', world)
    write('provider.te', provider)
    write('client.te', client)
    const raw = new WebAssembly.Instance(core('provider', 'plain.wasm')).exports
    for (const [name, n] of widths) {
      assert.equal(raw[name].length, n)
      assert.equal(raw[name](...values(n)), expected(n))
    }
    assert.equal(raw.cabi_realloc, undefined)
    reject(/type mismatch/, 'new', 'plain.wasm', '--world', 'provider')
    build('provider', '--world', 'provider')
    for (const [name, n] of widths) {
      assert.equal(invoke('provider', name + '(' + values(n).join(', ') + ')'), String(expected(n)))
    }
    build('client', '--world', 'client', ...[...widths.map(([name]) => name), 'notify']
      .flatMap(name => ['--import', 'host.' + name + '=' + name]))
    plug()
    assert.equal(invoke('app', 'answer()'), String(expected(16) + expected(17) + expected(64)))
    const host = Object.fromEntries(widths.map(([name, n]) => [name, (...args) => {
      assert.deepEqual(args, values(n))
      return expected(n)
    }]))
    host.notify = (...args) => assert.deepEqual(args, values(17))
    const plain = new WebAssembly.Instance(core('client', 'client-core.wasm'), { host })
    assert.equal(plain.exports.answer(), expected(16) + expected(17) + expected(64))
  })

  test(backend + ' aligns narrow signed values, floats and WIT aliases on a versioned interface', t => {
    const { write, build, plug, invoke } = project(t, backend)
    write('world.wit', mixedWit)
    write('provider.te', mixedProvider)
    write('client.te', mixedClient)
    const method = 'example:wide/ops@1.2.3#blend'
    build('provider', '--world', 'provider', '--export', 'localBlend=' + method)
    build('client', '--world', 'client', '--import', 'host.blend=' + method)
    plug()
    assert.equal(invoke('app', 'answer()'), '-7')
  })

  test(backend + ' preserves explicit parameter pointers and 16 flat parameters plus a result pointer', t => {
    const { write, build, invoke } = project(t, backend)
    write('world.wit', pointerWit)
    write('provider.te', pointerSource)
    build('provider')
    assert.equal(invoke('provider', 'sum(' + values(17).join(', ') + ')'), '42')
    write('world.wit', resultWit)
    write('client.te', resultSource)
    build('client', '--import', 'host.pair=pair')
  })

  test(backend + ' checks the parameter area and rejects invalid boolean lanes', t => {
    const { write, core } = project(t, backend)
    const params = signature(17).replace('a0: u32, a1: u32', 'a0: bool, a1: u64')
    write('world.wit', 'package example:checked;\n' +
      'world provider { export valid: func(' + params + ') -> bool; }\n' +
      'world client { import accept: func(' + signature(17) + ') -> bool; export check: func() -> bool; }')
    write('provider.te', 'export native fn valid(' + params + '): bool => a0 && a1 == u64(11) && a16 == u32(42);')
    // Inspect exactly the core that component build hands to wasm-tools.
    const abi = ['--component-wit', 'world.wit', '--world']
    const module = core('provider', 'provider-core.wasm', ...abi, 'provider')
    const fresh = () => new WebAssembly.Instance(module).exports
    const provider = fresh()
    const area = provider.cabi_realloc(0, 0, 8, 80)
    assert.equal(area % 8, 0)
    const fields = new DataView(provider.memory.buffer, area, 80)
    fields.setUint8(0, 1)
    fields.setBigUint64(8, 11n, true)
    fields.setUint32(72, 42, true)
    assert.equal(provider.valid(area), 1)
    assert.throws(() => fresh().cabi_realloc(0, 0, 8, -1), WebAssembly.RuntimeError)
    const short = fresh()
    const pointer = short.cabi_realloc(0, 0, 8, 8)
    assert.throws(() => short.valid(pointer), WebAssembly.RuntimeError)
    const invalid = fresh()
    const address = invalid.cabi_realloc(0, 0, 8, 80)
    new DataView(invalid.memory.buffer).setUint8(address, 2)
    assert.throws(() => invalid.valid(address), WebAssembly.RuntimeError)

    write('client.te', 'import native fn accept(' + signature(17) + '): bool from "wasm/host";\n' +
      'export native fn check(): bool => unsafe accept(' + values(17).join(', ') + ');')
    const client = core('client', 'client-core.wasm', ...abi, 'client', '--import', 'host.accept=accept')
    let flag = 1
    const host = { accept(pointer) {
      const bytes = new DataView(instance.exports.memory.buffer, pointer, 68)
      for (let i = 0; i < 17; ++i) assert.equal(bytes.getUint32(i * 4, true), i + 1)
      return flag
    } }
    const instance = new WebAssembly.Instance(client, { host })
    assert.equal(instance.exports.check(), 1)
    flag = 2
    assert.throws(() => instance.exports.check(), WebAssembly.RuntimeError)
  })

  test(backend + ' checks parameter types, result types and the existing scalar count limit', t => {
    const { write, build, reject, flags } = project(t, backend)
    write('provider.te', 'export native fn sum(' + signature(17) + '): u32 => a0 + a16;')
    write('world.wit', pointerWit)
    build('provider')
    // Keep the source and WIT pathname stable to catch stale ABI cache hits.
    write('world.wit', pointerWit.replace('a1: u32', 'a1: s32'))
    reject(/type mismatch/, 'build', 'provider.te', ...flags)
    write('world.wit', pointerWit.replace('-> u32', '-> s32'))
    reject(/type mismatch/, 'build', 'provider.te', ...flags)
    write('world.wit', pointerWit.replace(signature(17), signature(65)))
    write('provider.te', 'export native fn sum(' + signature(65) + '): u32 => a0 + a64;')
    reject(/up to 64 parameters/, 'build', 'provider.te', ...flags)
  })
}
