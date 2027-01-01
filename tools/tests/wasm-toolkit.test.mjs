import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, join, resolve } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'
import { environment, install, suites } from '../wasm-toolkit.mjs'

const script = fileURLToPath(new URL('../wasm-toolkit.mjs', import.meta.url))
function scratch(t) {
  const dir = mkdtempSync(join(tmpdir(), 'wasm toolkit '))
  t.after(() => rmSync(dir, { recursive: true, force: true }))
  return dir
}

test('test children receive absolute overrides and cannot reuse a Wasm compiler for native builds', () => {
  const source = {
    TEYRA: './local tools/compiler', TEYRA_STD_BUNDLE: 'my-sdk',
    TEYRA_WASM_TOOLKIT: 'my host', TEYRA_WIT_BINDGEN: '../other/generator',
    TEYRA_WASM_PROVIDER: 'own library', TEYRA_CLANG: './wasm clang',
    TEST_WASM_BACKEND: 'mismatch', CARGO_NET_OFFLINE: 'false',
  }
  const config = environment(source, true)
  assert.equal(config.env.CARGO_NET_OFFLINE, 'true')
  assert.equal(config.env.TEYRA, resolve(source.TEYRA))
  assert.equal(config.env.TEYRA_STD_BUNDLE, resolve(source.TEYRA_STD_BUNDLE))
  assert.equal(config.env.TEYRA_WIT_BINDGEN, resolve(source.TEYRA_WIT_BINDGEN))
  assert.equal(config.env.TEYRA_WASM_PROVIDER, resolve(source.TEYRA_WASM_PROVIDER))
  for (const group of ['runtime', 'bindings', 'direct', 'web']) {
    assert.equal(suites(group, config).child.TEYRA_CLANG, undefined)
  }
  for (const group of ['guest', 'component', 'llvm']) {
    assert.equal(suites(group, config).child.TEYRA_CLANG, resolve(source.TEYRA_CLANG))
  }
  assert.equal(suites('llvm', config).child.TEST_WASM_BACKEND, 'llvm')
  assert.equal(suites('direct', config).child.TEST_WASM_BACKEND, 'direct')
  assert.equal(suites('runtime', config).child.TEST_WASM_BACKEND, undefined)
  for (const backend of ['direct', 'llvm']) {
    const files = suites(backend, config).files.map(file => basename(file))
    assert.ok(files.includes('wasm-direct-tasks.test.mjs'))
    assert.ok(files.includes('wasm-async-control.test.mjs'))
    assert.ok(files.includes('wasm-globals.test.mjs'))
    assert.ok(files.includes('wasm-reactivity.test.mjs'))
    assert.equal(files.includes('wasm-llvm-wide.test.mjs'), backend === 'llvm')
  }
  assert.deepEqual(suites('guest', config).files.map(file => basename(file)),
                   ['wasm-guest.test.mjs', 'wasm-wait.test.mjs'])
  assert.equal(source.TEYRA, './local tools/compiler')
  assert.equal(source.CARGO_NET_OFFLINE, 'false')
})

test('the default Cargo profile, SDK clang and JavaScript jco resolve independently', () => {
  const source = { CARGO_TARGET_DIR: 'target dir', WASI_SDK_PATH: 'my wasi', TEYRA_JCO: 'entry.mjs' }
  const debug = environment(source, false)
  const release = environment(source, true)
  assert.equal(debug.output, resolve('target dir', 'debug'))
  assert.equal(release.output, resolve('target dir', 'release'))
  assert.equal(debug.env.TEYRA_JCO, resolve('entry.mjs'))
  assert.equal(debug.clang, resolve('my wasi', 'bin', process.platform === 'win32' ? 'clang.exe' : 'clang'))
})

test('backend tests include checked arithmetic, web checks its own declarations without native tools', t => {
  const modules = join(scratch(t), 'node_modules')
  const bin = join(modules, '.bin', 'jco')
  const js = join(modules, '@bytecodealliance', 'jco', 'dist', 'jco.js')
  const tsc = join(modules, 'typescript', 'lib', 'tsc.js')
  mkdirSync(join(modules, 'typescript', 'lib'), { recursive: true })
  writeFileSync(tsc, '')
  for (const TEYRA_JCO of [bin, js]) {
    const config = environment({ TEYRA_JCO }, false)
    const web = suites('web', config)
    assert.equal(web.child.TEYRA_TSC, tsc)
    assert.deepEqual(web.files.map(file => basename(file)), ['wasm-web.test.mjs'])
    assert.equal(environment({ TEYRA_JCO, TEYRA_TSC: 'ours.mjs' }, false).env.TEYRA_TSC, resolve('ours.mjs'))
  }
  for (const group of ['direct', 'llvm']) {
    const { files } = suites(group, environment({}, false))
    assert.ok(files.some(file => basename(file) === 'wasm-arithmetic.test.mjs'))
    assert.ok(files.some(file => basename(file) === 'wasm-collections.test.mjs'))
  }
})

test('local installation refuses existing destinations and incomplete pairs', t => {
  const cwd = scratch(t)
  const first = join(cwd, 'generator')
  const second = join(cwd, 'provider')
  const dest = join(cwd, 'a fresh directory')
  writeFileSync(first, 'one')
  assert.throws(() => install({ first, second }, dest), /missing file/)
  assert.equal(existsSync(dest), false)
  writeFileSync(second, 'two')
  install({ first, second }, dest)
  writeFileSync(first, 'changed')
  assert.throws(() => install({ first, second }, dest), { code: 'EEXIST' })
  assert.equal(readFileSync(join(dest, basename(first)), 'utf8'), 'one')
  assert.equal(readFileSync(join(dest, basename(second)), 'utf8'), 'two')
})

test('doctor reports every missing dependency before any integration test runs', t => {
  const cwd = scratch(t)
  const env = { ...process.env, TEYRA: './no compiler', WASM_TOOLS: './no parser',
    TEYRA_WIT_BINDGEN: './no generator', TEYRA_WASM_PROVIDER: './no provider' }
  const invoke = (...args) => spawnSync(process.execPath, [script, ...args], { cwd, env, encoding: 'utf8' })
  for (const command of ['doctor', 'test']) {
    const check = invoke(command, 'bindings')
    assert.equal(check.status, 1)
    assert.match(check.stderr, /4 unavailable dependencies/)
    assert.doesNotMatch(check.stdout, /Testing /)
  }
  const invalid = invoke('test', '../other')
  assert.equal(invalid.status, 1)
  assert.match(invalid.stderr, /Groups:/)
})

test('doctor checks the compiler capability even when a version is available', t => {
  const env = { ...process.env, TEYRA: process.execPath, WASM_TOOLS: '' }
  const result = spawnSync(process.execPath, [script, 'doctor', 'direct'], {
    env, cwd: scratch(t), encoding: 'utf8',
  })
  assert.equal(result.status, 1)
  assert.match(result.stderr, /missing support for --wasm-backend/)
  assert.doesNotMatch(result.stderr, /cargo|wasmtime|generator|jco/)
})
