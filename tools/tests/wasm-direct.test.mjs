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

const singleUpdate = `@wasm(backend: "direct", primary: "private")
fn bump(n: &mut i32) {
    if n < 0 { n = 20; return; }
    n += 1;
}

fn relay(n: &mut i32): void => bump(n);

fn repeat(n: &mut i32, count: i32) {
    if count == 0 { return; }
    relay(&mut n);
    repeat(n, count - 1);
}

fn add(n: &mut i32, value: i32) { n += value; }

export native fn update(n: i32): i32 {
    let x = n;
    repeat(x, 2);
    add(x, x);
    return x;
}
`

const multipleUpdates = `@wasm(backend: "direct", primary: "private", features: "multivalue")
fn adjust(n: &mut i32, total: &mut i64, by: i32 = 1): i32 {
    n += by;
    if n < 0 {
        total += 7;
        return n;
    }
    total -= 3;
    return n * 2;
}

fn forward(n: &mut i32, total: &mut i64): i32 => adjust(total: total, n: n);

export native fn pair(n: i32): i64 {
    let x = n;
    let y: i64 = 100;
    const result = forward(&mut x, &mut y);
    return y * 10000 + i64(x) * 100 + i64(result);
}

fn replace(dst: &mut i32, by: i32): i32 {
    const previous = dst;
    dst += by;
    return previous;
}

export native fn nested(n: i32): i32 {
    let x = n;
    const previous = replace(by: replace(x, 1), dst: x);
    return x * 100 + previous;
}

fn change(n: &mut u8, scale: &mut f64, active: &mut bool) {
    n += 2;
    scale += 1.5;
    active = !active;
}

export native fn mixed(n: u8): f64 {
    let byte = n;
    let scale: f64 = 5.0;
    let active = false;
    change(active: active, scale: scale, n: byte);
    return active ? scale + f64(byte) : 0.0;
}
`

function localCalls(t, backend, code, options = []) {
  const { source, command, path } = project(t)
  writeFileSync(source, code)
  const result = command(backend, ['build', ...args, '--prod', ...options, '-o', 'out.wasm'])
  assert.equal(result.status, 0, result.error?.message ?? result.stderr)
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', path])
  const module = new WebAssembly.Module(readFileSync(path))
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  return new WebAssembly.Instance(module).exports
}

for (const backend of backends) {
  test(backend + ' writes back one mutable scalar across returns and recursion without multivalue', t => {
    const e = localCalls(t, backend, singleUpdate)
    assert.deepEqual(Object.keys(e), ['update'])
    assert.deepEqual([-1, 0, 1, 7, 20].map(e.update), [42, 4, 6, 18, 44])
    assert.throws(() => e.update(2147483647), WebAssembly.RuntimeError)
    assert.equal(e.update(1), 6)
  })

  test(backend + ' keeps multiple mutable results private across named and default arguments', t => {
    const e = localCalls(t, backend, multipleUpdates)
    assert.deepEqual(Object.keys(e).sort(), ['mixed', 'nested', 'pair'])
    assert.deepEqual([0, 3, -2].map(e.nested), [101, 704, -301])
    assert.deepEqual([-9, 0, 4].map(e.pair), [1069192n, 970102n, 970510n])
    assert.deepEqual([0, 5, 253].map(e.mixed), [8.5, 13.5, 261.5])
    assert.throws(() => e.mixed(254), WebAssembly.RuntimeError)
    assert.equal(e.mixed(0), 8.5)
  })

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

test('direct honors CLI overrides for hidden multivalue results', t => {
  const input = multipleUpdates.replace(', features: "multivalue"', '')
  const e = localCalls(t, 'direct', input, ['--wasm-features', 'multivalue'])
  assert.equal(e.pair(0), 970102n)
  const { source, command } = project(t)
  writeFileSync(source, multipleUpdates)
  const refused = command('direct', ['check', ...args, '--wasm-features', 'none'])
  assert.equal(refused.status, 1)
  assert.match(refused.stderr, /multivalue/)
})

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
    ['export native fn demo(n: i32): i32 { const f = (x: i32) => x + n; return f(1); }', /direct/],
    [
      'fn pair(a: &mut i32, b: &mut i32) { a += 1; b += 1; } ' +
      'export native fn bad(n: i32): i32 { let x = n; pair(x, x); return x; }',
      /conflicting borrows|exclusive access/
    ],
    [
      'fn pair(a: &mut i32, b: &mut i32) { a += 1; b += 1; } ' +
      'export native fn bad(n: i32): i32 { let x = n; pair(&mut x, &mut x); return x; }',
      /conflicting reference|conflicting borrows/
    ],
    [
      'fn bump(n: &mut i32) { n += 1; } ' +
      'export native fn bad(n: i32) { bump(n + 1); }',
      /mutable|stored|writable/
    ],
    ['export native fn bad(n: &mut i32): i32 { n += 1; return n; }', /by-value parameters/],
    [
      'import native fn bad(n: &mut i32): void from "wasm/test" as "bad"; ' +
      'export native fn demo(n: i32): i32 { unsafe bad(n); return n; }',
      /by-value parameters/
    ],
    [
      'fn bump(n: &mut i32): i32 { n += 1; return n; } ' +
      'export native fn bad(n: i32): i32 { let x = n; return bump(x); }',
      /multivalue/
    ],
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

const valueFixtures = new URL('../../compiler/tests/fixtures/wasm/', import.meta.url)
for (const backend of backends) {
  test(backend + ' lowers generic variants, fixed arrays, nullable methods and typed iteration', t => {
    const source = readFileSync(new URL('direct_composites.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (let seed = -32; seed < 100; ++seed) {
      assert.equal(e.options(seed), seed < 0 ? -5 : seed + 6)
      assert.equal(e.fixed(seed), 3 * seed - 4)
      assert.equal(e.tuple(seed), seed + 5)
      assert.equal(e.mutate(seed), 10)
      assert.equal(e.narrow(seed), seed < 0 ? -1 : seed + 1)
      assert.equal(e.starts(seed), seed < 0 ? 8 : seed)
      assert.equal(e.optionalMethod(seed), seed < 0 ? -20 : seed + 3)
      assert.equal(e.optionalIndex(seed), seed < 0 ? -30 : seed)
      if (backend === 'direct') {
        // Native dev and prod agree. The LLVM wasm32 backend currently
        // reads stale data for these two destructuring plans.
        assert.equal(e.pattern(seed), seed < 0 ? -1 : seed + 14)
        assert.equal(e.total(seed), seed + 2)
      }
    }
    assert.deepEqual([-3, 0, 1, 2, 3, 4, 5, 100].map(e.texts), [1, 1, 1, 4, 4, 4, -1, -1])
  })

  test(backend + ' preserves nested ownership, checked tags, UTF-16 and array bounds', t => {
    const { source, path, command } = project(t)
    copyFileSync(new URL('direct_values.te', valueFixtures), source)
    copyFileSync(new URL('owned_values.te', valueFixtures), join(source, '..', 'owned_values.te'))
    const result = command(backend, ['build', ...args, '--prod', '-o', 'out.wasm'])
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', path])
    const module = new WebAssembly.Module(readFileSync(path))
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    const e = new WebAssembly.Instance(module).exports
    for (let seed = -32; seed < 100; seed++) {
      const initial = seed * 12 + 13
      assert.equal(e.records(seed), initial * 1000 + initial + 61)
      assert.equal(e.variants(seed), seed < 0 ? -8 : seed === 0 ? -4 : initial)
      assert.equal(e.optional(seed), seed < 0 ? -19 : seed)
      assert.equal(e.nested(seed), seed + 12)
    }
    assert.deepEqual([-1, 0, 1, 2, 3, 4, 5].map(e.units), [-1, 65, 0, 55357, 56898, 55296, -1])
    assert.deepEqual([0, 1, 2].map(e.dynamicIndex), [3, 5, 9])
    assert.equal(e.repeated(10000), 533280)
    for (const at of [-2147483648, -1, 3, 2147483647]) {
      assert.throws(() => e.dynamicIndex(at), WebAssembly.RuntimeError)
    }
    assert.equal(e.dynamicIndex(1), 5)
  })
}

test('direct keeps mutable projections private, reuses memory and permits reentrant imports', t => {
  const { source, path, command } = project(t)
  copyFileSync(new URL('direct_places.te', valueFixtures), source)
  for (const features of ['none', 'bulk-memory']) {
    const result = command('direct', ['build', ...args, '--prod', '--wasm-features', features, '-o', 'out.wasm'])
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', path])
    const module = new WebAssembly.Module(readFileSync(path))
    const marks = []
    const e = new WebAssembly.Instance(module, {
      check: {
        mark: n => (marks.push(n), n),
        reenter: n => e.detached(n)
      }
    }).exports
    const adjacent = new Uint8Array(e.adjacent.buffer)
    adjacent.fill(0xed)
    assert.deepEqual([-1, 0, 1, 42].map(e.detached), [5, 5, 4, 4])
    assert.deepEqual([-1, 0, 1, 42].map(e.changed), [101, 101, 101, 101])
    assert.deepEqual([0, 1, 2].map(e.unitsChanged), [946, 946, 946])
    assert.deepEqual([-1, 0, 1, 2, 100].map(e.edits), [130, 130, 121, 512, 512])
    assert.deepEqual([-3, 0, 100].map(e.spread), [-5, 1, 201])
    assert.equal(e.order(7), 82)
    assert.deepEqual(marks, [2, 1, 7])
    assert.throws(() => e.dynamicPanic(-42), WebAssembly.RuntimeError)
    assert.equal(marks.at(-1), -42)
    assert.equal(e.reentrant(10), 18)
    for (const n of [-2147483648, -1, 3, 2147483647]) {
      assert.throws(() => e.unitsChanged(n), WebAssembly.RuntimeError)
    }
    for (const n of [-2147483648, -1, 1048576, 2147483647]) {
      assert.throws(() => e.reserve(n), WebAssembly.RuntimeError)
    }
    for (let i = 0; i < 20; i++) assert.equal(e.reserve(600000), 600000)
    assert.ok(e.memory.buffer.byteLength <= 1048576)
    assert.ok(adjacent.every(byte => byte === 0xed))
  }
})
