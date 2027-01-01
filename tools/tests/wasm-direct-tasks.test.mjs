import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']

function build(t, backend, name, options = []) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra guest continuations '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  if (name === 'arguments') {
    // Use the checked native regression with a synchronous core entrypoint.
    const source = new URL('../../tests/fixtures/asynchronous/scoped_async_owned_arguments.te', import.meta.url)
    const body = readFileSync(source, 'utf8').replace('    sleep', '    runReady, Poll, sleep')
      .replace('async fn main(): int => int(await verify());', `
export native fn run(): int {
    const job = verify();
    match runReady(512) { Err(_) => {return -1;}, Ok(_) => {} }
    return match job.poll() { Poll.Ready(value) => int(value), _ => -2 };
}`)
    writeFileSync(join(cwd, 'main.te'), body)
  } else {
    const source = new URL('../../compiler/tests/fixtures/wasm/guest_' + name + '.te', import.meta.url)
    copyFileSync(source, join(cwd, 'main.te'))
  }
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'missing-clang')
  const result = spawnSync(cli, ['build', 'main.te', '--lib', '--prod', '--target', 'wasm32-unknown-unknown',
    '--wasm-backend', backend, ...options, '-o', 'guest.wasm'], { cwd, encoding: 'utf8', env, timeout: 120000 })
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', 'guest.wasm'], { cwd })
  const module = new WebAssembly.Module(readFileSync(join(cwd, 'guest.wasm')))
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  return new WebAssembly.Instance(module).exports
}

function repeat(e, check) {
  check()
  const size = e.memory.buffer.byteLength
  for (let i = 0; i < 1000; i++) check()
  assert.equal(e.memory.buffer.byteLength, size)
}

for (const backend of backends) {
  test(backend + ' retires a mutable child before its suspended owner', t => {
    const e = build(t, backend, 'loans')
    repeat(e, () => {
      assert.equal(e.scoped(5), 24)
      assert.equal(e.scoped(0), 0)
    })
  })

  test(backend + ' pins projected borrowed fields and rejects stale handles', t => {
    const e = build(t, backend, 'borrow')
    repeat(e, () => {
      assert.equal(e.nested(5), 19)
      assert.equal(e.nested(0), 0)
      assert.equal(e.nested(-1), 0)
      assert.equal(e.nested(10), 24)
    })
  })

  test(backend + ' finishes evaluating owned arguments before activating a loan', t => {
    const e = build(t, backend, 'arguments')
    repeat(e, () => assert.equal(e.run(), 0))
  })

  test(backend + ' resumes nested branches, loops and partially built records once', t => {
    const e = build(t, backend, 'resume')
    repeat(e, () => {
      assert.equal(e.resume(1), 35)
      assert.equal(e.resume(0), 41)
    })
    assert.equal(e.waiting(), 0)
    assert.equal(e.launch(), 1)
    assert.equal(e.waiting(), 1)
  })
}

if (backends.includes('direct')) {
  test('direct runs suspended closures, cancellation, groups and task-local context', t => {
    const e = build(t, 'direct', 'tasks', ['--wasm-features', 'multivalue'])
    repeat(e, () => {
      assert.equal(e.exercise(2), 2)
      assert.equal(e.exercise(1), 3)
      assert.equal(e.exercise(-7), -7)
      assert.equal(e.exercise(0), 0)
      assert.equal(e.steps(), 3)
      assert.equal(e.fanout(), 213)
      assert.equal(e.groupCancel(), 22)
    })
  })
}
