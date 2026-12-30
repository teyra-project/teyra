import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, readFileSync, writeFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const compiler = process.env.TEYRA || 'teyra'
const fixture = fileURLToPath(new URL('../../compiler/tests/fixtures/wasm/direct_scalars.te', import.meta.url))
const args = ['main.te', '--lib', '--target', 'wasm32-unknown-unknown']
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-scalar-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const source = join(cwd, 'main.te')
  copyFileSync(fixture, source)
  const path = join(cwd, 'out.wasm')
  const command = (backend, flags) => {
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
    if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'clang-is-absent')
    else flags.push('--wasm-backend', backend)
    return spawnSync(compiler, flags, { env, cwd, encoding: 'utf8', timeout: 90000 })
  }
  function build(backend, order = []) {
    const result = command(backend, ['build', ...args, '--prod', '-o', 'out.wasm'])
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', path])
    const module = new WebAssembly.Module(readFileSync(path))
    assert.deepEqual(WebAssembly.Module.imports(module), [{ module: 'test', name: 'mark', kind: 'function' }])
    const { exports } = new WebAssembly.Instance(module, { test: { mark: n => (order.push(n), n) } })
    assert.equal(exports.order(), 5)
    assert.deepEqual(order, [2, 7])
    order.length = 0
    assert.deepEqual([0, 7, 22, -3].map(exports.selectKey), [1, 2, 3, 4])
    assert.deepEqual(order, [0, 7, 5, 10, 22, 5, 10, 22, -3, 5, 10, 22])
    assert.ok(!('memory' in exports))
    order.length = 0
    return exports
  }
  return { source, path, build, command }
}

function verifyIntegers(e, bits, signed, prefix) {
  const min = signed ? -(1n << BigInt(bits - 1)) : 0n
  const max = (1n << BigInt(bits - (signed ? 1 : 0))) - 1n
  const lane = x => bits === 64 ? BigInt.asIntN(64, x) : Number(BigInt.asIntN(32, x))
  const values = [0n, 1n, 2n, min, min + 1n, max, max - 1n, 1n << BigInt(bits / 2)]
  if (signed) values.push(-1n, -2n, -17n)
  for (const a of values) for (const b of values) {
    for (const [op, n] of [['Add', a + b], ['Sub', a - b], ['Mul', a * b]]) {
      const name = prefix ? prefix + op : op.toLowerCase()
      const invoke = () => e[name](lane(a), lane(b))
      const message = name + '(' + a + ', ' + b + ')'
      if (n >= min && n <= max) assert.equal(invoke(), lane(n), message)
      else assert.throws(invoke, WebAssembly.RuntimeError, message)
    }
  }
}

for (const backend of backends) {
  test(backend + ' follows checked control flow and traps on integer overflow', t => {
    const e = project(t).build(backend)
    assert.equal(e.triangular(8), 50)
    assert.equal(e.triangular(1000), 10094)
    assert.equal(e.factorial(5), 120)
    assert.equal(e.checkedGate(13), 0)
    assert.throws(() => e.checkedGate(12), WebAssembly.RuntimeError)
    assert.throws(() => e.checkedGate(42), WebAssembly.RuntimeError)
    assert.equal(e.checkedGate(18), 5)
    assert.deepEqual([-2, -1, 0, 2, 3, 4].map(e.selectValue), [-8, 0, 11, 21, 100, 0])
    assert.deepEqual([0, 4].map(e.selectBool), [-1, 5])
    assert.deepEqual([0, 1, -4].map(e.selectBorrowed), [1, 3, -2])
    assert.deepEqual([0n, 3n, 4n, -1n].map(e.selectLane), [-1, 1, 0, 2])
    assert.deepEqual([0, 4, 6, 8].map(e.selectLoop), [0, 9, 42, 9])
    assert.equal(e.gcd(270, 192), 6)
    assert.equal(e.branch(0), 10)
    assert.equal(e.branch(9), 20)
    assert.equal(e.compare(0), 0)
    assert.equal(e.compare(15), 1)
    assert.equal(e.shift(1, 31), -2147483648)
    assert.equal(e.signedShift(-20n, 2), -5n)
    assert.equal(e.normalize(4), 1.125)
    assert.equal(e.scale(1.25, 3), -2.5)
    assert.equal(e.truncate(-4.99), -4)
    assert.equal(e.narrow(-2147483648n), -2147483648)
    assert.equal(e.widen(-1), 4294967295n)
    assert.equal(e.byteAdd(250, 5), 255)
    assert.equal(e.shortDiv(-10, 2), -5)
    for (const fail of [
      () => e.neg(-2147483648), () => e.div(1, 0), () => e.div(-2147483648, -1),
      () => e.rem(-2147483648, -1), () => e.longRem(-(1n << 63n), -1n),
      () => e.shift(1, -1), () => e.shift(1, 32), () => e.signedShift(1n, 64),
      () => e.truncate(NaN), () => e.truncate(Infinity), () => e.truncate(2147483648),
      () => e.narrow(2147483648n), () => e.narrow(-2147483649n), () => e.toUnsigned(-1),
      () => e.shortDiv(-32768, -1), () => e.byteAdd(255, 1)
    ]) assert.throws(fail, WebAssembly.RuntimeError, fail.toString())
    verifyIntegers(e, 8, false, 'byte')
    verifyIntegers(e, 8, true, 'tiny')
    verifyIntegers(e, 16, false, 'ushort')
    verifyIntegers(e, 16, true, 'short')
    verifyIntegers(e, 32, true, '')
    verifyIntegers(e, 64, true, 'long')
    verifyIntegers(e, 32, false, 'word')
    verifyIntegers(e, 64, false, 'wide')
  })
}

test('direct evaluates defaults after supplied arguments and preserves scalar borrows', t => {
  const { source, build } = project(t)
  writeFileSync(source, readFileSync(source, 'utf8') + `
fn amount(a: i32, b: i32 = unsafe mark(10), c: i32 = unsafe mark(3)): i32 => a + b * c;
fn value(n: &i32): i32 => n * 2;
fn transfer(n: &move i32): i32 => n + 1;

export native fn defaulted(a: i32): i32 => amount(a);
export native fn listed(): i32 => amount(c: unsafe mark(4), a: unsafe mark(7));
export native fn borrowed(n: i32): i32 => value(n) + value(&n);
export native fn moved(n: i32): i32 => transfer(n);

fn preset(n: i32 = value(5)): i32 => n;
export native fn readPreset(): i32 => preset();
`)
  const order = []
  const e = build('direct', order)
  assert.equal(e.defaulted(8), 38)
  assert.equal(e.listed(), 47)
  assert.deepEqual(order, [10, 3, 4, 7, 10])
  assert.equal(e.readPreset(), 10)
  assert.equal(e.borrowed(5), 20)
  assert.equal(e.moved(5), 6)
})

test('direct rejects unsupported code at check and build and preserves the previous artifact', t => {
  const { source, path, build, command } = project(t)
  build('direct')
  const good = readFileSync(path)
  for (const [input, diagnostic] of [
    ['export native fn demo(n: i32): i32 { const items = [n]; return items[0]; }', /direct/],
    ['fn bump(n: &mut i32) { n += 1; } export native fn demo(n: i32): i32 { let x = n; bump(x); return x; }', /mutable/],
    ['export native fn demo(n: i32) { panic(n > 0 ? "positive" : "other"); }', /panic requires a string literal/],
    ['let counter: i32 = 1; const next: i32 = counter + 1; export native fn demo(n: i32): i32 => next;', /unsupported direct dependency/],
    ['const first: i32 = second; const second: i32 = first; export native fn demo(n: i32): i32 => first;', /unsupported direct dependency/],
    ['export native fn demo(n: i32): i32 => n + true;', /type|operator|numeric|integer/],
    ['export native fn demo(n: i32): i32 => n;', /LLVM backend/]
  ]) {
    writeFileSync(source, '@wasm(backend: "direct")\n' + input)
    const flags = diagnostic.source === 'LLVM backend' ? ['--wasm-opt', '2'] : []
    for (const mode of ['check', 'build']) {
      const result = command('direct', [mode, ...args, ...flags, ...(mode === 'build' ? ['-o', 'out.wasm'] : [])])
      assert.equal(result.status, 1)
      assert.match(result.stderr, diagnostic)
      assert.deepEqual(readFileSync(path), good)
    }
  }
})
