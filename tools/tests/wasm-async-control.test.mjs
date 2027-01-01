import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']
const fixtures = new URL('../../compiler/tests/fixtures/wasm/', import.meta.url)

function project(t, name, backend, main = '') {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-async-control-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const source = readFileSync(new URL(name + '.te', fixtures), 'utf8')
  writeFileSync(join(cwd, 'main.te'), source + '\n' + main)
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'no-clang')
  const args = backend === 'native' ? ['run', 'main.te', '--memory-check'] :
    ['build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
      '--wasm-backend', backend, '-o', 'guest.wasm']
  const result = spawnSync(cli, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (backend === 'native') return
  const file = join(cwd, 'guest.wasm')
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', file])
  const mod = new WebAssembly.Module(readFileSync(file))
  assert.deepEqual(WebAssembly.Module.imports(mod), [])
  return new WebAssembly.Instance(mod).exports
}

function repeat(memory, check) {
  check()
  const initial = memory.buffer.byteLength
  for (let i = 0; i < 128; ++i) check()
  assert.equal(memory.buffer.byteLength, initial)
}

if (backends.includes('llvm')) {
  test('native joins and borrowed array loops unwind on errors and cancellation', t => {
    project(t, 'guest_join_iteration', 'native', `fn main() {
    for (let i = 0; i < 30; i += 1) {
        for (let mode = 0; mode < 3; mode += 1) {
            const expected = mode == 0 ? 42 : mode;
            if joined(mode) != expected || walked(mode) != expected { panic("join or iteration"); }
        }
    }
}`)
  })

  test('native context dispatch drains nested work and releases cancelled or rejected inputs', t => {
    project(t, 'guest_dispatch', 'native', `fn main() {
    if !open() { panic("open"); }
    for (let i = 0; i < 30; i += 1) {
        for (let mode = 0; mode <= 2; mode += 1) {
            if sequence(mode) != 1 { panic("sequence"); }
            if suspended(mode) != 1 { panic("suspend"); }
        }
        if synchronous() != 1 { panic("sync"); }
    }
    if feedback(9999) != 0 || feedback(10000) != 1 || feedback(2) != 0 { panic("feedback"); }
    if !close() { panic("close"); }
}`)
  })

  test('native async control paths release all allocations', t => {
    project(t, 'guest_async_control', 'native', `fn main() {
    for (let mode = 0; mode < 3; mode += 1) {
        if exercise(mode) != 1 { panic("nested async control failed"); }
    }
}`)
    project(t, 'guest_nested_captures', 'native', `fn main() {
    if siblings(0) != 1 || siblings(1) != 1 { panic("borrowed siblings outlived their owner"); }
}`)
    project(t, 'guest_channel_control', 'native', `fn main() {
    if choices() != 1 || rejected() != 1 || zero() != 1 { panic("channel observer failed"); }
}`)
  })
}

for (const backend of backends) {
  test(backend + ' joins selection tasks and unwinds borrowed array loops across await', t => {
    const guest = project(t, 'guest_join_iteration', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2]) {
        const expected = mode === 0 ? 42 : mode
        assert.equal(guest.joined(mode), expected)
        assert.equal(guest.walked(mode), expected)
      }
    })
  })

  test(backend + ' keeps nested generic awaits, callbacks and loop defers across Err and cancellation', t => {
    const guest = project(t, 'guest_async_control', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2]) assert.equal(guest.exercise(mode), 1)
    })
  })

  test(backend + ' releases borrowed child captures on timeout, success and parent cancellation', t => {
    const guest = project(t, 'guest_borrowed_channel', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2, 3]) assert.equal(guest.borrowed(mode), 1, 'mode ' + mode)
    })
  })

  test(backend + ' retires all captured siblings before a parked or reentrantly cancelled parent', t => {
    const guest = project(t, 'guest_nested_captures', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1]) assert.equal(guest.siblings(mode), 1, 'mode ' + mode)
    })
  })

  test(backend + ' cancels owned channel inputs on rejected races and missing or cancelled timers', t => {
    const guest = project(t, 'guest_channel_control', backend)
    repeat(guest.memory, () => {
      assert.equal(guest.choices(), 1)
      assert.equal(guest.rejected(), 1)
      assert.equal(guest.zero(), 1)
      assert.equal(guest.unavailable(), 1)
      assert.equal(guest.simultaneous(), 1)
      for (const mode of [0, 1, 2, 3]) assert.equal(guest.timer(mode), 1)
    })
  })
}
