import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { copyFileSync, mkdtempSync, readFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']

function guest(t, backend, name, dependencies = []) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra global storage '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  for (const file of [name, ...dependencies]) {
    copyFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_' + file + '.te', import.meta.url),
      join(cwd, file === name ? 'main.te' : 'guest_' + file + '.te'))
  }
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'no-clang')
  const result = spawnSync(cli, ['build', 'main.te', '--lib', '--prod', '--target', 'wasm32-unknown-unknown',
    '--wasm-backend', backend, '--wasm-features', 'multivalue', '-o', 'guest.wasm'],
  { cwd, env, encoding: 'utf8', timeout: 120000 })
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', 'guest.wasm'], { cwd })
  const module = new WebAssembly.Module(readFileSync(join(cwd, 'guest.wasm')))
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  return () => new WebAssembly.Instance(module).exports
}

for (const backend of backends) {
  test(backend + ' evaluates property receivers and indices once and preserves grouped setters', t => {
    const e = guest(t, backend, 'properties')()
    assert.equal(e.deepProjection(), 7)
    let size
    for (let i = 0; i <= 1000; i++) {
      assert.equal(e.projection(), 42)
      assert.equal(e.savedHandle(), 1103)
      assert.equal(e.early(), 3)
      assert.equal(e.suspend(true), 3)
      assert.equal(e.suspend(false), 13)
      if (!i) size = e.memory.buffer.byteLength
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })

  test(backend + ' keeps lazy globals, isolates instances and releases scoped global loans on all exits', t => {
    const create = guest(t, backend, 'globals', ['globals_model'])
    const e = create()
    const other = create()
    assert.equal(e.current(), 2)
    assert.throws(() => create().cycle(), WebAssembly.RuntimeError)
    let size
    for (let i = 0; i <= 1000; i++) {
      assert.equal(e.step(1), i * 3 + 1)
      assert.equal(e.once(), 2)
      assert.equal(e.importedStep(), 6 + i)
      assert.equal(e.replace(i), 1)
      assert.equal(e.current(), i)
      assert.equal(e.borrow(), i * 3 + 3)
      assert.equal(e.current(), i + 2)
      assert.equal(e.resumeWrite(i + 3), 6)
      assert.equal(e.current(), i + 3)
      if (!i) size = e.memory.buffer.byteLength
    }
    assert.equal(e.memory.buffer.byteLength, size)
    assert.equal(other.current(), 2)
    assert.equal(other.step(1), 1)
    assert.equal(other.importedStep(), 6)
    assert.throws(() => other.conflict(), WebAssembly.RuntimeError)
    assert.equal(e.step(0), 3003)
  })
}

if (backends.includes('direct')) {
  test('direct channels wake in FIFO order with cancellation, selection and timers', t => {
    const e = guest(t, 'direct', 'channels')()
    let size
    for (let i = 0; i <= 1000; i++) {
      assert.equal(e.fifo(), 123456)
      assert.equal(e.cancelReceivers(), 1)
      assert.equal(e.selection(), 17)
      assert.equal(e.variants(), 42)
      assert.equal(e.bounded(), 42)
      assert.equal(e.timers(), 42)
      if (!i) size = e.memory.buffer.byteLength
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}
