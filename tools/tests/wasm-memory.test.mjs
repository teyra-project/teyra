import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, readFileSync, writeFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const compiler = process.env.TEYRA || 'teyra'
const fixture = fileURLToPath(new URL('../../compiler/tests/fixtures/wasm/multi_memory.te', import.meta.url))
const args = ['main.te', '--lib', '--target', 'wasm32-unknown-unknown']
const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-memory-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  copyFileSync(fixture, join(cwd, 'main.te'))
  function command(argv, child = env) {
    return spawnSync(compiler, argv, { cwd, env: child, encoding: 'utf8', timeout: 90000 })
  }
  function build(backend, extra = []) {
    const child = backend === 'direct' ? { ...env, TEYRA_CLANG: join(cwd, 'absent-clang') } : env
    const result = command(['build', ...args, '--prod', '--wasm-backend', backend, ...extra, '-o', 'out.wasm'], child)
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    const binary = readFileSync(join(cwd, 'out.wasm'))
    if (process.env.WASM_TOOLS) {
      execFileSync(process.env.WASM_TOOLS, ['validate', 'out.wasm'], { cwd })
      if (backend === 'direct') {
        const wat = execFileSync(process.env.WASM_TOOLS, ['print', 'out.wasm'], { cwd, encoding: 'utf8' })
        // This fixture has only one real call, to the imported host function.
        // Every named memory operation must be emitted directly in the caller.
        assert.deepEqual([...wat.matchAll(/\bcall (\d+)/g)].map(m => m[1]), ['0'])
        const signatures = [...wat.matchAll(/^\s*\(type \(;\d+;\) (\(func.*)$/gm)].map(m => m[1])
        assert.ok(signatures.length > 1)
        assert.equal(new Set(signatures).size, signatures.length)
      }
    }
    const module = new WebAssembly.Module(binary)
    assert.deepEqual(WebAssembly.Module.imports(module), [{ module: 'env', name: 'twice', kind: 'function' }])
    const { exports } = new WebAssembly.Instance(module, { env: { twice: x => 2 * x } })
    return exports
  }
  return { cwd, build, command }
}

for (const backend of backends) {
  test(backend + ' enforces the declared primary cap and a CLI override independently of named memories', t => {
    const { cwd, build } = project(t)
    const file = join(cwd, 'main.te')
    function check(expectedPages, extra = []) {
      const e = build(backend, ['--wasm-primary', 'export', ...extra])
      const start = e.memory.buffer.byteLength / 65536
      assert.ok(start >= 1 && start <= expectedPages)
      assert.equal(e.memory.grow(expectedPages - start), start)
      assert.throws(() => e.memory.grow(1), RangeError)
      assert.equal(e.pages(), 1)
      assert.equal(e.extend(2), 1)
      assert.equal(e.extend(1), -1)
      assert.equal(e.exchange(4, 120, 121), 120)
    }
    check(16)
    writeFileSync(file, '@wasm(primaryBytes: 2097152)\n' + readFileSync(file, 'utf8'))
    check(32)
    check(48, ['--wasm-primary-bytes', '3145728'])
    check(32)
  })

  test(backend + ' shares only the requested memory and keeps host function indexes', t => {
    const { build } = project(t)
    const e = build(backend)
    assert.deepEqual(Object.keys(e).sort(), ['clear', 'doubled', 'exchange', 'extend', 'frame', 'longValue', 'pages', 'readSigned', 'real', 'reveal'])
    assert.equal(e.doubled(21), 42)
    const view = new Uint8Array(e.frame.buffer)
    assert.equal(e.exchange(42, 11, 255), 11)
    assert.equal(view[42], 255)
    assert.equal(e.readSigned(42), -1)
    e.reveal(42, 1)
    assert.equal(view[42], 11)
    e.clear(42, 1)
    assert.equal(view[42], 0)
    assert.equal(e.real(57, Math.PI), Math.PI)
    assert.equal(new DataView(e.frame.buffer).getFloat64(57, true), Math.PI)
    assert.equal(e.longValue(1023, -9007199254740993n), -9007199254740993n)
    assert.equal(e.pages(), 1)
    assert.throws(() => e.exchange(65536, 1, 2), WebAssembly.RuntimeError)
    assert.throws(() => e.real(65529, 0), WebAssembly.RuntimeError)
    assert.equal(e.extend(2), 1)
    assert.equal(e.pages(), 3)
    assert.equal(e.extend(1), -1)
    assert.equal(e.frame.buffer.byteLength, 3 * 65536)
    assert.throws(() => e.exchange(65536, 1, 2), WebAssembly.RuntimeError)
    assert.equal(e.longValue(65536, 4n), 4n)
    const changed = build(backend, ['--wasm-memory', 'frame:2:2:export', '--wasm-primary', 'export'])
    assert.ok(changed.memory instanceof WebAssembly.Memory)
    assert.equal(changed.pages(), 2)
    assert.equal(changed.extend(1), -1)
    assert.equal(build(backend).pages(), 1)
    if (backend === 'llvm') {
      const unoptimized = build(backend, [
        '--wasm-opt', '0', '--wasm-stack', '131072', '--wasm-features', 'bulk-memory,simd128'
      ])
      assert.equal(unoptimized.exchange(5, 230, 9), 230)
      const compact = build(backend, ['--wasm-opt', 'z'])
      assert.equal(compact.exchange(5, 15, 96), 15)
    }
  })
}

test('reject configuration mistakes, incompatible signatures and foreign headers before publication', t => {
  const { cwd, command } = project(t)
  const probe = join(cwd, 'main.te')
  const before = readFileSync(probe, 'utf8')
  for (const [input, diagnostic] of [
    [before.replace('memory.frame"', 'memory.missing"'), /undeclared WebAssembly memory/],
    [before.replace('value: i32', 'value: i64').replace('put(at, b)', 'put(at, i64(b))'), /memory parameter/],
    [before.replace('maximum: 3', 'maximum: 0'), /memory maximum/],
    ['@wasm(primaryBytes: 1048577)\n' + before, /aligned to 65536/],
    ['@wasm(primaryBytes: 134283264)\n' + before, /exceeds 134217728/],
    [before.replace('bulk-memory', '-Wl,--allow-undefined'), /unsupported WebAssembly target feature/]
  ]) {
    writeFileSync(probe, input)
    const result = command(['check', ...args])
    assert.equal(result.status, 1, result.stderr)
    assert.match(result.stderr, diagnostic)
  }
  writeFileSync(probe, 'import {f} from "./other"; export native fn use(): i32 => f();')
  writeFileSync(join(cwd, 'other.te'), '@wasm(backend: "llvm") export fn f(): i32 => 1;')
  const result = command(['check', ...args])
  assert.equal(result.status, 1, result.stderr)
  assert.match(result.stderr, /entry module/)
})
