import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const clang = process.env.TEYRA_CLANG ||
  (process.env.WASI_SDK_PATH ? join(process.env.WASI_SDK_PATH, 'bin', 'clang') : 'clang')

const arithmetic = `
fn pair(a: u64, b: u64): u128 => (u128(a) << 64) | u128(b);
export native fn divide(a: u64, b: u64, d: u64): u64 => u64(pair(a, b) / u128(d));
export native fn top(a: u64, b: u64): u64 => u64((u128(a) * u128(b)) >> 64);
export native fn real(a: u64, b: u64): f64 => f64(pair(a, b));
export native fn shift(a: u64, b: u64, k: int): u64 => u64(pair(a, b) >> k);
export native fn signedDivide(a: i64, b: u64, d: i64): i64 => i64(((i128(a) << 64) | i128(b)) / i128(d));
`
const compare = `
fn less(x: i128, y: i128): bool => x < y;
export native fn compare(a: i64, b: u64): bool => less(i128(a), i128(b));
`

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra wasm scalar integers '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  function build(source, options = [], reject) {
    writeFileSync(join(cwd, 'main.te'), source)
    const file = join(cwd, 'guest.wasm')
    const result = spawnSync(compiler, ['build', 'main.te', '--lib', '--prod', '--target',
      'wasm32-unknown-unknown', '--wasm-backend', 'llvm', ...options, '-o', file],
    { cwd, env, encoding: 'utf8', timeout: 90000 })
    if (reject) {
      assert.equal(result.status, 1, result.error?.message ?? result.stdout + result.stderr)
      assert.match(result.stderr, reject)
      return
    }
    assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
    if (env.WASM_TOOLS) {
      const flags = options.includes('none') ? ['--features=mvp'] : []
      execFileSync(env.WASM_TOOLS, ['validate', ...flags, file])
    }
    const module = new WebAssembly.Module(readFileSync(file))
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    return new WebAssembly.Instance(module).exports
  }
  return { cwd, env, build }
}

test('llvm links the target integer helpers for scalar-only guests without importing a host runtime', t => {
  const { build } = project(t)
  for (const flags of [[], ['--wasm-features', 'none', '--memory-check']]) {
    const e = build(arithmetic, flags)
    const mask = (1n << 64n) - 1n
    for (const hi of [0n, 1n, 3n, 11n, 1024n, 0x7ffffffen]) {
      for (const lo of [0n, 1n, 0xdeadbeefn, mask]) {
        const value = (hi << 64n) | lo
        const d = hi + 7n
        assert.equal(e.divide(hi, lo, d), BigInt.asIntN(64, value / d))
        assert.equal(e.top(hi, lo), (hi * lo) >> 64n)
        assert.equal(e.real(hi, lo), Number(value))
        assert.equal(e.shift(hi, lo, 67), value >> 67n)
        assert.equal(e.signedDivide(-hi, lo, d * 3n), ((-hi << 64n) | lo) / (d * 3n))
      }
    }
    assert.equal(e.top(mask, mask), -2n)
    assert.throws(() => e.divide(1n, 0n, 0n), WebAssembly.RuntimeError)
  }
})

test('llvm keeps internal wide integers out of the core import and export ABI', t => {
  const { build } = project(t)
  build('export native fn echo(n:i128):i128=>n;', [], /WebAssembly scalar exports support only/)
  build('export native fn value():u128=>1;', [], /WebAssembly scalar exports support only/)
  build('struct Pair { value:u128; } export native fn echo(n:Pair):Pair=>n;', [], /WebAssembly scalar exports support only/)
  build('import native fn take(v:i128):i32 from "wasm/example" as "take"; ' +
    'export native fn probe():i32=>unsafe take(i128(1));', [], /WebAssembly host imports/)
})

test('llvm scalar component resolves internal wide division through the selected WASI SDK',
  { skip: !process.env.WASI_SDK_PATH && 'needs WASI SDK' }, t => {
    const { cwd, env } = project(t)
    writeFileSync(join(cwd, 'main.te'), `
export native fn quotient(high: u64, d: u64): u64 => u64((u128(high) << 64) / u128(d));
`)
    const component = (...args) => execFileSync(compiler, ['component', ...args],
      { cwd, env, encoding: 'utf8', timeout: 90000 }).trim()
    component('build', 'main.te', '--wasm-features', 'none', '--prod', '-o', 'wide.wasm')
    component('validate', 'wide.wasm')
    assert.equal(component('run', 'wide.wasm', '--invoke', 'quotient(3, 7)'), String((3n << 64n) / 7n))
  })

test('llvm can compare wide values without compiler-rt and ignores archives for the host',
  { skip: process.platform === 'win32' && 'uses a POSIX Clang wrapper' }, t => {
    const { cwd, build, env } = project(t)
    const wrapper = join(cwd, 'target-clang')
    const unrelated = join(cwd, 'libclang_rt.builtins.a')
    writeFileSync(unrelated, 'unrelated host archive')
    writeFileSync(wrapper, `#!/bin/sh
for flag in "$@"; do
  if [ "$flag" = "--print-libgcc-file-name" ]; then
    printf '%s\\n' "$OTHER_ARCHIVE"
    exit 0
  fi
done
exec "$REAL_WASM_CLANG" "$@"
`, { mode: 0o700 })
    env.TEYRA_CLANG = wrapper
    env.REAL_WASM_CLANG = clang
    env.OTHER_ARCHIVE = unrelated
    const e = build(compare)
    assert.equal(e.compare(-1n, 0n), 1)
    assert.equal(e.compare(2n, 1n), 0)
    assert.equal(e.compare(0n, -1n), 1)
    build(arithmetic, [], /wasm32 compiler-rt.*WASI_SDK_PATH/)

    // A cached comparison must be invalidated when an archive at the same
    // target path is replaced. The first archive is empty but well-formed.
    const target = join(cwd, 'wasm32-unknown-wasip1')
    mkdirSync(target)
    env.OTHER_ARCHIVE = join(target, 'libclang_rt.builtins.a')
    writeFileSync(env.OTHER_ARCHIVE, '!<arch>\n')
    assert.equal(build(compare).compare(-1n, 0n), 1)
    writeFileSync(env.OTHER_ARCHIVE, 'invalid archive')
    build(compare, [], /WebAssembly library linking/)
  })
