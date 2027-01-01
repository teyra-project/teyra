import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, cpSync, readFileSync, writeFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, dirname, join } from 'node:path'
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
  const command = (backend, flags, overrides = {}) => {
    const env = { ...process.env, ...overrides, TEYRA_BUILD_WORKER: '0' }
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

function localCalls(t, backend, code, options = [], imports) {
  const { source, command, path } = project(t)
  writeFileSync(source, code)
  const result = command(backend, ['build', ...args, '--prod', ...options, '-o', 'out.wasm'])
  assert.equal(result.status, 0, result.error?.message ?? result.stderr)
  if (process.env.WASM_TOOLS) {
    const mvp = options.includes('none') ? ['--features=mvp'] : []
    execFileSync(process.env.WASM_TOOLS, ['validate', ...mvp, path])
  }
  const module = new WebAssembly.Module(readFileSync(path))
  if (!imports) assert.deepEqual(WebAssembly.Module.imports(module), [])
  return new WebAssembly.Instance(module, imports).exports
}

for (const backend of backends) {
  test(backend + ' protects scoped lambda inputs, mutable writeback and live nested aliases on MVP', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
import { clone, share, write, read, readWith, writeWith, readWithMove } from "std/memory";
struct Payload { labels: string[]; }
export native fn probe(n: int): int {
    const scalar = share(clone(n));
    const first = write(scalar, value => { value += 2; return value * 3; });
    const left = read(scalar, value => value + n);
    const right = read(scalar, value => value);
    const saved = share(new Payload { labels: ["first"] });
    const before = read(saved, item => clone(item));
    writeWith(saved, "second", (item, label) => { item.labels.push(clone(label)); });
    const seen = readWithMove(saved, before, (now, old) => {
        if now.labels[1] != "second" || old.labels.length != 1 { return -1; }
        return now.labels.length + old.labels.length;
    });
    return first + left + right + seen;
}
export native fn conflict(): int {
    const cell = share(12);
    return readWith(cell, cell, (value, alias) => write(alias, other => { other += 2; return other; }));
}`, ['--wasm-features', 'none'])
    const initial = e.memory.buffer.byteLength
    for (let n = -500; n <= 500; ++n) assert.equal(e.probe(n), n * 6 + 13)
    assert.equal(e.memory.buffer.byteLength, initial)
    assert.throws(() => e.conflict(), WebAssembly.RuntimeError)
  })

  test(backend + ' keeps empty-prefix and empty-suffix text joins independent across indexed writes', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
import { fromCodeUnits } from "std/text";
fn joined(prefix: bool, text: &string, empty: &string): string {
    return prefix ? empty + text : text + empty;
}
export native fn probe(): int {
    const empty = fromCodeUnits([]);
    let value = fromCodeUnits([u16(65), u16(0), u16(0xd888)]);
    let left = joined(true, value, empty);
    let right = joined(false, value, empty);
    if left != value || right != left || left < right || value > left { return -1; }
    left[0] = "X";
    value[1] = "Z";
    right[2] = "R";
    if value != fromCodeUnits([u16(65), u16(90), u16(0xd888)]) { return -2; }
    if left != fromCodeUnits([u16(88), u16(0), u16(0xd888)]) { return -3; }
    if right != fromCodeUnits([u16(65), u16(0), u16(82)]) { return -4; }
    return joined(true, empty, empty) == "" ? 1 : -5;
}`, ['--wasm-features', 'none'])
    assert.equal(e.probe(), 1)
    const bytes = e.memory.buffer.byteLength
    for (let i = 0; i < 1000; ++i) assert.equal(e.probe(), 1)
    assert.equal(e.memory.buffer.byteLength, bytes)
  })

  test(backend + ' keeps empty arrays independent when repeated mutable calls grow every element width', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
import { clone } from "std/memory";
import { capacity } from "std/collections";
struct Entry { data: string[]; }
fn append<T>(target: &mut T[], item: T) { target.push(item); }
fn filled<T>(item: T): T[] {
    let result: T[] = [];
    const snapshot = clone(result);
    const other: T[] = [];
    for (let i = 0; i < 9; i += 1) { append(result, clone(item)); }
    if snapshot.length != 0 || other.length != 0 || other.capacity() != 0 { panic("shared write"); }
    return result;
}
export native fn probe(): int {
    if filled<u8>(255)[8] != 255 || filled<u16>(65535)[8] != 65535 { return -1; }
    if filled<int>(-23)[8] != -23 || filled<u64>(18446744073709551615)[8] != 18446744073709551615 { return -2; }
    let entries = filled(new Entry { data: ["ok"] });
    const copy = clone(entries);
    entries[0].data[0] = "other";
    entries[8].data.push("next");
    if copy[0].data[0] != "ok" || copy[8].data.length != 1 { return -3; }
    return entries[0].data.length == 1 && entries[8].data[0] == "ok" && entries[8].data[1] == "next" ? 1 : -4;
}`, ['--wasm-features', 'none'])
    assert.equal(e.probe(), 1)
    const bytes = e.memory.buffer.byteLength
    for (let i = 0; i < 129; ++i) assert.equal(e.probe(), 1)
    assert.equal(e.memory.buffer.byteLength, bytes)
  })

  test(backend + ' keeps distinct schema limits and recursive paths across shared JSON helpers', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
import { parse, SchemaErrorKind } from "std/schema";
@derive(Schema) struct Small { @max(1) data: int[]; }
@derive(Schema) struct Large { @max(2) data: int[]; }
@derive(Schema) struct Tree { value: int; children: Tree[]; }
export native fn probe(): int {
    const value = "{\\"data\\":[1,2]}";
    match parse<Small>(value) {
        Err(error) => { if error.path != "/data" || error.kind != SchemaErrorKind.TypeMismatch { return -1; } },
        _ => { return -2; }
    }
    match parse<Large>(value) { Ok(item) => { if item.data[1] != 2 { return -3; } }, Err(_) => { return -4; } }
    let deep = "{\\"value\\":0,\\"children\\":[]}";
    for (let depth = 0; depth < 40; depth += 1) {
        deep = "{\\"value\\":0,\\"children\\":[" + deep + "]}";
    }
    return match parse<Tree>(deep) {
        Ok(_) => -5,
        Err(error) => error.kind == SchemaErrorKind.LimitExceeded && error.path.length > 0 ? 1 : -6
    };
}`, ['--wasm-features', 'none'])
    assert.equal(e.probe(), 1)
    const bytes = e.memory.buffer.byteLength
    for (let i = 0; i < 12; ++i) assert.equal(e.probe(), 1)
    assert.equal(e.memory.buffer.byteLength, bytes)
  })

  test(backend + ' checks UTF-16 reads through match, propagation and stored Results on MVP', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
import { codeUnit } from "std/internal/text_access";
import { fromCodeUnits } from "std/text";
import { share, read, write } from "std/memory";
fn at(trace: &Shared<int>): int { write(trace, n => { n = n * 10 + 1; }); return 0; }
fn source(trace: &Shared<int>): string { write(trace, n => { n = n * 10 + 2; }); return "A"; }
fn checked(text: &string, i: int): Result<int, string> => Ok(codeUnit(text, i)?);
fn reading(text: &string, i: int): int => match codeUnit(text, i) {
    Err(error) => error == "code unit index out of bounds" ? -1 : -2,
    Ok(unit) => unit
};
export native fn probe(): int {
    const text = fromCodeUnits([u16(0), u16(0xd888), u16(0xffff)]);
    if reading(text, 0) != 0 || reading(text, 1) != 0xd888 || reading(text, 2) != 0xffff { return -1; }
    if reading(text, -1) != -1 || reading(text, 3) != -1 { return -2; }
    match checked(text, 2) { Ok(u) => { if u != 0xffff { return -3; } }, Err(_) => { return -4; } }
    match checked(text, -1) {
        Ok(_) => { return -5; },
        Err(error) => { if error != "code unit index out of bounds" { return -6; } }
    }
    const trace = share(0);
    match codeUnit(index: at(trace), text: source(trace)) {
        Ok(u) => { if u != 65 { return -7; } },
        Err(_) => { return -8; }
    }
    const stored = codeUnit(text, 1);
    return match stored { Ok(u) => u == 0xd888 && read(trace, n => n) == 12 ? 1 : -9, Err(_) => -10 };
}`, ['--wasm-features', 'none'])
    for (let i = 0; i < 1001; ++i) assert.equal(e.probe(), 1)
  })

  test(backend + ' honors a baseline override through array growth and overlapping moves', t => {
    const source = `@wasm(backend: "direct", features: "bulk-memory")
import { shift, unshift } from "std/collections";
import { clone } from "std/memory";
struct Item { title: string; n: int; }
export native fn verify(n: int): int {
    let values: Item[] = [];
    for (let i = 0; i < n; i += 1) {
        values.push(new Item { title: "a🙂", n: i });
    }
    let copy = clone(values);
    copy.unshift(new Item { title: "", n: -1 });
    copy[1].title = "b";
    const _ = copy.shift();
    return values[0].title.length + copy[0].title.length + copy[n - 1].n;
}`
    const e = localCalls(t, backend, source, ['--wasm-features', 'none'])
    for (const n of [1, 3, 17, 100, 1025]) assert.equal(e.verify(n), n + 3)
  })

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

function mvpModule(t, input, flags = ['--wasm-features', 'none']) {
  const { source, command, path } = project(t)
  writeFileSync(source, input)
  const result = command('direct', ['build', ...args, '--prod', ...flags, '-o', 'out.wasm'])
  assert.equal(result.status, 0, result.error?.message ?? result.stderr)
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', '--features=mvp', path])
  return new WebAssembly.Module(readFileSync(path))
}

const recursiveValue = `@wasm(backend: "direct", primary: "export")

import { clone } from "std/memory";
struct Link<T> { value: T; children: Link<T>[]; }
fn parent<T>(child: &move Link<T>, value: T): Link<T> {
    let node: Link<T> = new Link { value, children: [] };
    node.children.pushMove(child);
    return node;
}
fn buildTree(depth: int): int {
    let tree: Link<int> = new Link { value: -1, children: [] };
    for (let i = 0; i < depth; i += 1) {
        tree = parent(tree, i);
    }
    let copy = clone(tree);
    tree.children.clear();
    return copy.value + copy.children.length;
}
export native fn walk(depth: int): int {
    // Reuse storage inside a single export. Entry arena resets cannot
    // disguise a lost child, a stale free-list cursor, or a leaked tree.
    let answer = 0;
    for (let i = 0; i < 4; i += 1) {
        const found = buildTree(depth);
        if found != (depth == 0 ? -1 : depth) { return -2; }
        answer = found;
    }
    return answer;
}`

test('direct drops deeply shared children without consuming the host call stack', t => {
  const guest = new WebAssembly.Instance(mvpModule(t, recursiveValue)).exports
  assert.equal(guest.walk(8000), 8000)
  const bytes = guest.memory.buffer.byteLength
  for (let i = 0; i < 8; i++) {
    assert.equal(guest.walk(8000), 8000)
    assert.equal(guest.walk(0), -1)
    assert.equal(guest.memory.buffer.byteLength, bytes)
  }
  assert.throws(() => guest.walk(100000), WebAssembly.RuntimeError)
})

test('direct reuses a larger primary memory for repeated 100000-node drops', t => {
  const guest = new WebAssembly.Instance(mvpModule(t, recursiveValue,
    ['--wasm-features', 'none', '--wasm-primary-bytes', '16777216'])).exports
  assert.equal(guest.walk(100000), 100000)
  const bytes = guest.memory.buffer.byteLength
  assert.ok(bytes > 1048576 && bytes <= 16777216)
  assert.equal(guest.walk(100000), 100000)
  assert.equal(guest.memory.buffer.byteLength, bytes)
})

test('direct honors CLI overrides for hidden multivalue results', t => {
  const input = multipleUpdates.replace(', features: "multivalue"', '')
  const e = localCalls(t, 'direct', input, ['--wasm-features', 'multivalue'])
  assert.equal(e.pair(0), 970102n)
  for (const module of [mvpModule(t, multipleUpdates), mvpModule(t, input, [])]) {
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    const guest = new WebAssembly.Instance(module).exports
    assert.deepEqual(Object.keys(guest).sort(), ['mixed', 'nested', 'pair'])
    assert.deepEqual([0, 3, -2].map(guest.nested), [101, 704, -301])
    assert.deepEqual([-9, 0, 4].map(guest.pair), [1069192n, 970102n, 970510n])
    assert.deepEqual([0, 5, 253].map(guest.mixed), [8.5, 13.5, 261.5])
    assert.throws(() => guest.mixed(254), WebAssembly.RuntimeError)
    assert.equal(guest.mixed(0), 8.5)
  }
})

test('direct MVP isolates typed writes across recursion, host reentry and instances', t => {
  const module = mvpModule(t, `@wasm(backend: "direct", primary: "private")
import native fn nested(depth: i32): i32 from "wasm/test" as "nested";

fn update(dst: &mut i32, other: &mut i64, depth: i32): i32 {
    dst += depth;
    other += i64(depth);
    if depth == 0 { return dst; }
    const received = unsafe nested(depth);
    const inside = update(dst, other, depth - 1);
    dst += received;
    other += 1;
    return inside + received;
}

export native fn run(seed: i32, depth: i32): i64 {
    let x = seed;
    let y: i64 = 100;
    const z = update(x, y, depth);
    return y * 1000000 + i64(x) * 1000 + i64(z);
}

fn shift(first: &mut f32, second: &mut f64): f64 {
    first += f32(1.5);
    second -= 0.25;
    return f64(first) + second;
}

export native fn swapped(): f64 {
    let first = f32(3.0);
    let second = 8.0;
    const both = shift(first, second);
    return f64(first) * 1000.0 + second * 100.0 + both;
}
`)
  assert.deepEqual(WebAssembly.Module.imports(module), [{ module: 'test', name: 'nested', kind: 'function' }])
  function instance(delta) {
    const guest = new WebAssembly.Instance(module, {
      test: { nested(depth) {
        assert.equal(guest.swapped(), 5287.25)
        assert.equal(guest.run(9, 0), 100009009n)
        return depth + delta
      } }
    }).exports
    assert.deepEqual(Object.keys(guest).sort(), ['run', 'swapped'])
    return guest
  }
  const a = instance(0)
  const b = instance(2)
  for (let depth = 0; depth < 16; ++depth) {
    const sum = depth * (depth + 1) / 2
    const expected = delta => BigInt((100 + sum + depth) * 1000000 + (5 + 2 * sum + delta * depth) * 1001)
    assert.equal(a.run(5, depth), expected(0))
    assert.equal(b.run(5, depth), expected(2))
    assert.equal(a.run(5, depth), expected(0))
  }
})

test('direct plans a nullable dynamic field even when all reachable callers pass null', t => {
  const module = mvpModule(t, `@wasm(backend: "direct")
interface Marker { readonly value: int; }
fn read(value: (dyn Marker) | null): int {
    if value == null { return 7; }
    return value.value;
}
export native fn probe(): int => read(null);`)
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  assert.equal(new WebAssembly.Instance(module).exports.probe(), 7)
})

test('direct MVP preserves scalar writes through defers, callbacks, witnesses and recursive JSON', t => {
  const module = mvpModule(t, `@wasm(backend: "direct")
import { share, read, write } from "std/memory";
import { parse, stringify } from "std/json";

fn touch(value: &mut int): int {
    const old = value;
    value += 3;
    return old;
}

fn nested(value: &mut int): int {
    defer {
        let scratch = 99;
        const _ = touch(scratch);
    }
    return touch(value);
}

interface Step { apply(v: &mut int): int; }
struct Shifter { delta: int; }
fn Shifter.apply(self: &Self, v: &mut int): int {
    v += self.delta;
    return v + 1;
}

export native fn probe(n: int): int {
    const step: dyn Step = new Shifter { delta: 4 };
    const callback: fn(&mut int): int = nested;
    let value = n;
    const before = callback(value);
    const after = step.apply(value);
    const cell = share(value);
    const previous = write(cell, item => nested(item));
    return before * 1000 + after * 100 + previous * 10 + read(cell, item => item);
}

export native fn json(): int {
    const input = "[0.125,[1,2,3],null]";
    const value = match parse(input) { Ok(v) => v, Err(_) => { return -1; } };
    return match stringify(value) { Ok(text) => text == input ? 1 : 0, Err(_) => -2 };
}
`)
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  const guest = new WebAssembly.Instance(module).exports
  assert.equal(guest.json(), 1)
  const bytes = guest.memory.buffer.byteLength
  for (let n = -100; n <= 100; ++n) {
    assert.equal(guest.probe(n), n * 1111 + 880)
    assert.equal(guest.json(), 1)
  }
  assert.equal(guest.memory.buffer.byteLength, bytes)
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
    [
      'fn make(text: &string): fn(): int { const view: &string = text; return () => view.length; } ' +
      'export native fn stale(): int { let owner = "old"; const get = make(owner); owner += "!"; return get(); }',
      /cannot change or move an owner while a reference remains in use/
    ],
    [
      'fn make(): fn(): int { let n = 1; const v: &mut int = n; return (): int => { v += 1; return v; }; } ' +
      'export native fn probe(): int { const c = make(); return c(); }',
      /reference would outlive its local owner/
    ],
    [
      'fn make(v: &mut int): fn(): int { const h: &mut int = v; return (): int => { h += 1; return h; }; } ' +
      'export native fn probe(): int { let n = 2; const c = make(n); n += 3; return c(); }',
      /cannot read an owner while an exclusive reference remains in use/
    ],
    [
      'export native fn probe(): int { let n = 2; const v: &mut int = n; ' +
      'const c = (): int => { v += 1; return v; }; n = 1; return c(); }',
      /cannot change or move an owner while a reference remains in use/
    ],
    [
      'async fn make(): int { let n = 1; const v: &mut int = n; ' +
      'const op = async (): int => { v += 1; return v; }; return await op(); } ' +
      'export native fn probe(): int { const f = make(); return 0; }',
      /scoped callback must be a synchronous checked lambda/
    ],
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
  test(backend + ' mutates whole match bindings and detaches nested enum payloads', t => {
    const source = readFileSync(new URL('direct_mutable_match.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source, ['--wasm-features', 'none'])
    assert.equal(e.whole(36), 42)
    assert.equal(e.nested(), 11)
    const initial = e.memory.buffer.byteLength
    for (let n = -500; n < 500; n++) {
      assert.equal(e.whole(n), n + 6)
      assert.equal(e.nested(), 11)
    }
    assert.equal(e.memory.buffer.byteLength, initial)
  })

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
      assert.equal(e.pattern(seed), seed < 0 ? -1 : seed + 14)
      assert.equal(e.total(seed), seed + 2)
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
    for (let i = 0; i < 20; i++) {
      assert.equal(e.reserve(600000), 600000)
      assert.equal(e.transferred(600000), 14)
    }
    assert.equal(e.interrupted(40), 360)
    for (const seed of [-9, 0, 11]) assert.equal(e.aliasAfterMove(seed), seed * 1010 + 102)
    assert.ok(e.memory.buffer.byteLength <= 1048576)
    assert.ok(adjacent.every(byte => byte === 0xed))
  }
})

function digest(text) {
  let result = text.length
  for (let i = 0; i < text.length; ++i) result = (result * 31 + text.charCodeAt(i)) % 1000003
  return result
}

for (const backend of backends) {
  test(backend + ' formats signed minima, unsigned maxima and interpolated UTF-16 text', t => {
    const source = readFileSync(new URL('direct_format.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (const n of [0n, 1n, -1n, -10n, 4294967296n, -(1n << 63n), (1n << 63n) - 1n]) {
      assert.equal(e.decimal(n), digest(String(n)))
      assert.equal(e.positive(n), digest(String(BigInt.asUintN(64, n))))
    }
    for (const n of [-2147483648, -1000, -1, 0, 1, 10, 2147483647]) {
      assert.equal(e.format(n), digest('🙂' + n + '=' + (n < 0) + ', ok=' + (n >= 0)))
    }
    assert.equal(e.repeated(0), digest(''))
    assert.equal(e.repeated(10000), digest('#9999'))
    for (const [value, spelling] of [
      [0, '0'], [-0, '-0'], [0.1, '0.10000000000000001'], [Number.MIN_VALUE, '4.9406564584124654e-324'],
      [Number.MAX_VALUE, '1.7976931348623157e+308'], [NaN, 'nan'], [Infinity, 'inf'], [-Infinity, '-inf']
    ]) assert.equal(e.wide(value), digest(spelling))
    for (const [value, spelling] of [
      [0, '0'], [-0, '-0'], [0.1, '0.1'], [2 ** -149, '1e-45'], [2 ** -126, '1.1754944e-38'],
      [100000, '1e+05'], [3.4028234663852886e38, '3.4028235e+38'], [NaN, 'nan'],
      [Infinity, 'inf'], [-Infinity, '-inf']
    ]) assert.equal(e.narrow(value), digest(spelling))
    assert.equal(e.interpolated(0.1, 0.1), digest('[0.1|0.10000000000000001|local]'))
    for (const [tag, text] of ['label', '0.10000000000000001', '-9007199254740993', 'false'].entries()) {
      assert.equal(e.selected(tag, 0.1), digest(text + '/' + text))
    }
  })
}

function canonical(t, features = 'none', file = 'direct_abi.te', imports) {
  const source = readFileSync(new URL(file, valueFixtures), 'utf8')
  const e = localCalls(t, 'direct', source, ['--wasm-features', features], imports)
  const view = () => new DataView(e.memory.buffer)
  const read = address => view().getUint32(address, true)
  const write = (address, n) => view().setUint32(address, n, true)
  const alloc = (n, alignment = 1) => e.cabi_realloc(0, 0, alignment, n)
  function bytes(data, alignment = 1) {
    const p = alloc(data.byteLength, alignment)
    new Uint8Array(e.memory.buffer, p, data.byteLength).set(new Uint8Array(data.buffer, data.byteOffset, data.byteLength))
    return [p, data.length]
  }
  const text = value => bytes(new TextEncoder().encode(value))
  const numbers = array => bytes(new Int32Array(array), 4)
  const readText = p => new TextDecoder('utf-8', { fatal: true }).decode(new Uint8Array(e.memory.buffer, read(p), read(p + 4)))
  const readNumbers = p => Array.from(new Int32Array(e.memory.buffer, read(p), read(p + 4)))
  function row(p, id, label, values) {
    const [name, units] = text(label)
    const [data, count] = numbers(values)
    view().setUint8(p, 1)
    view().setBigInt64(p + 8, id, true)
    write(p + 16, name)
    write(p + 20, units)
    write(p + 24, data)
    write(p + 28, count)
  }
  function readRow(p) {
    return [view().getUint8(p), view().getBigInt64(p + 8, true), readText(p + 16), readNumbers(p + 24)]
  }
  function list(values, allocate) {
    const p = alloc(values.length * 8, 4)
    for (let i = 0; i < values.length; ++i) {
      const [base, length] = allocate(values[i])
      write(p + 8 * i, base)
      write(p + 8 * i + 4, length)
    }
    return [p, values.length]
  }
  const readStrings = p => Array.from({ length: read(p + 4) }, (_, i) => readText(read(p) + i * 8))
  return { e, alloc, bytes, text, numbers, read, write, view, readText, readNumbers, row, readRow, list, readStrings }
}

if (backends.includes('direct')) {
  test('direct MVP computes exact floating remainders including subnormals and signed zero', t => {
    const e = localCalls(t, 'direct', `@wasm(backend: "direct")
export native fn doubleRem(x: f64, y: f64): f64 => x % y;
export native fn singleRem(x: f32, y: f32): f32 { let r = x; r %= y; return r; }
`, ['--wasm-features', 'none'])
    const values = [0, -0, 1, -2, 5.5, -5.5, 0.1, 2 ** -149, 2 ** -126, 3.4028234663852886e38,
      Number.MIN_VALUE, Number.MIN_VALUE * 3, 2 ** -1022, Number.MAX_VALUE, Infinity, -Infinity, NaN]
    for (const x of values) for (const y of values) {
      assert.equal(e.doubleRem(x, y), x % y)
      assert.equal(e.singleRem(x, y), Math.fround(x) % Math.fround(y))
    }
  })

  test('direct MVP keeps 128-bit arithmetic, decimal text and JSON exact', t => {
    const { e, text, readText } = canonical(t, 'none', 'direct_wide.te')
    const pair = n => [BigInt.asIntN(64, n >> 64n), BigInt.asIntN(64, n)]
    function string(name, ...args) {
      const address = e[name](...args)
      const value = readText(address)
      e['cabi_post_' + name](address)
      return value
    }
    const top = 1n << 127n
    const word = 1n << 64n
    const mask = 2n * top - 1n
    for (const signed of [true, false]) {
      const name = signed ? 'signedOp' : 'unsignedOp'
      const min = signed ? -top : 0n
      const max = signed ? top - 1n : mask
      const fit = n => signed ? BigInt.asIntN(128, n) : BigInt.asUintN(128, n)
      const cases = [min, min + 1n, 0n, 1n, 3n, word - 1n, word, word + 1n, max - 1n, max]
      if (signed) cases.push(-1n, -3n, -word - 1n)
      for (const n of [0x10203040n, 0x123456789abcdeffn, 0xfedcba98765432100123456789abcdefn]) {
        cases.push(fit(n), fit(n << 32n))
      }
      for (const a of cases) {
        const input = pair(a)
        const check = (op, b, result) => {
          const call = () => string(name, op, ...input, ...pair(b))
          const message = name + '(' + op + ', ' + a + ', ' + b + ')'
          if (result == null || result < min || result > max) assert.throws(call, WebAssembly.RuntimeError, message)
          else assert.equal(call(), String(result), message)
        }
        for (const b of cases) {
          const invalid = !b || (signed && a === min && b === -1n)
          const results = [a + b, a - b, a * b, invalid ? null : a / b, invalid ? null : a % b, a & b, a | b, a ^ b]
          results.forEach((n, op) => check(op, b, n))
        }
        for (const b of [0n, 1n, 63n, 64n, 65n, 127n, 128n, word, max]) {
          check(8, b, b < 128n ? fit(a << b) : null)
          check(9, b, b < 128n ? a >> b : null)
          if (signed && b < 128n) assert.equal(string('logical', ...input, Number(b)), String((a & mask) >> b))
        }
        check(10, 0n, fit(~a))
        if (signed) {
          check(11, 0n, -a)
          check(8, -1n, null)
          assert.equal(e.toDouble(...input), Number(a))
          assert.equal(e.range(...input), a === max ? 2 : a < 0n ? -1 : a ? 1 : 0)
        } else {
          assert.equal(e.toSingle(...input), Math.fround(Number(a)))
          assert.equal(e.hashPair(...input), 1)
        }
      }
    }

    assert.equal(e.toInt(...pair(-word / 2n)), -word / 2n)
    assert.equal(e.toWord(...pair(word - 1n)), -1n)
    assert.equal(e.toByte(...pair(255n)), 255)
    assert.equal(e.smallShift(...pair(63n)), -word / 2n)
    for (const [name, n] of [['toInt', word / 2n], ['toInt', -word / 2n - 1n], ['toWord', -1n],
      ['toByte', word], ['toByte', 256n], ['signedAsUnsigned', -1n], ['unsignedAsSigned', top],
      ['smallShift', 64n], ['smallShift', word]]) {
      assert.throws(() => e[name](...pair(n)), WebAssembly.RuntimeError)
    }
    assert.equal(string('signedAsUnsigned', ...pair(top - 1n)), String(top - 1n))
    assert.equal(string('unsignedAsSigned', ...pair(top - 1n)), String(top - 1n))
    // Rounding via f64 would lose the final bit in this f32 halfway case.
    const large = 1n << 100n
    assert.equal(e.toSingle(...pair(large + (1n << 76n))), 2 ** 100)
    assert.equal(e.toSingle(...pair(large + (1n << 76n) + 1n)), 2 ** 100 + 2 ** 77)
    assert.equal(e.toDouble(...pair(-large - (1n << 47n) - 1n)), -(2 ** 100 + 2 ** 48))
    assert.equal(string('fromSingle', -(2 ** 127)), String(-top))
    assert.throws(() => e.fromSingle(2 ** 127), WebAssembly.RuntimeError)
    for (const value of [0, -0.7, -2.5, 2 ** 63, 2 ** 76 + 2 ** 25, -(2 ** 127), 2 ** 127, 2 ** 128, NaN, Infinity]) {
      for (const signed of [true, false]) {
        const call = () => string(signed ? 'fromDouble' : 'fromPositive', value)
        const n = Math.trunc(value)
        if (n >= (signed ? -top : 0n) && n < (signed ? top : top * 2n)) assert.equal(call(), String(BigInt(n)))
        else assert.throws(call, WebAssembly.RuntimeError)
      }
    }
    const wire = (id, n) => '{"id":' + id + ',"numbers":[' + n + ']}'
    const json = (id, n) => string('json', ...text(wire(id, n)))
    assert.equal(json(mask, -top), wire(mask, -top))
    assert.equal(json(1, top - 1n), wire(1, top - 1n))
    for (const id of [-1, 0, mask + 1n]) assert.equal(json(id, 1), '/id')
    for (const n of [top, -top - 1n, '1.0']) assert.equal(json(1, n), '/numbers/0')
    const size = e.memory.buffer.byteLength
    assert.equal(e.repeat(50000), 25000)
    assert.equal(e.memory.buffer.byteLength, size)
  })

  test('direct canonical records, options, results, lists and joined variant lanes round trip', t => {
    for (const features of ['none', 'bulk-memory']) {
      const { e, alloc, text, numbers, read, view, readText, readNumbers, row, readRow } = canonical(t, features)
      for (const source of ['', 'A\0B', 'α🙂1', '𐀀\u007f\u0080\u07ff\u0800\ud7ff\ue000\uffff\u{10ffff}', 'あ'.repeat(25000)]) {
        assert.equal(e.units(...text(source)), source.length)
        const p = e.echo(...text(source))
        assert.equal(readText(p), source)
        e.cabi_post_echo(p)
      }
      assert.equal(e.digest(1, 9007199254740993n, ...text('α🙂'), ...numbers([3, 4])), 9007199254740999n)
      const batch = alloc(96, 8)
      for (let i = 0; i < 3; ++i) row(batch + i * 32, BigInt(i), 'a', [1, 2])
      assert.equal(e.batch(batch), 15n)
      assert.equal(e.fixed(...numbers([1, 2, 7])), 10)
      assert.deepEqual([0, 1, 2].map(e.state), [0, 1, 2])
      const vector = e.numbers(...numbers([-1, 7, -10]))
      assert.deepEqual(readNumbers(vector), [3, 7, -10, 42])
      e.cabi_post_numbers(vector)
      const absent = e.nullable(0, -1, 123)
      assert.equal(view().getUint8(absent), 0)
      e.cabi_post_nullable(absent)
      const present = e.nullable(1, ...text('x🙂'))
      assert.equal(view().getUint8(present), 1)
      assert.equal(readText(present + 4), 'x🙂')
      e.cabi_post_nullable(present)
      for (const [tag, bits] of [[0, 0x3fc00000n], [1, -9n], [2, 0x3ff8000000000000n]]) {
        const p = e.choice(tag, bits)
        assert.equal(view().getUint8(p), tag)
        if (tag === 0) assert.equal(view().getFloat32(p + 8, true), 1.5)
        if (tag === 1) assert.equal(view().getBigInt64(p + 8, true), -9n)
        if (tag === 2) assert.equal(view().getFloat64(p + 8, true), 1.5)
        e.cabi_post_choice(p)
      }
      const idle = e.handle(0, 0, 0)
      assert.equal(view().getUint8(idle), 1)
      assert.equal(readText(idle + 4), 'idle')
      e.cabi_post_handle(idle)
      const string = e.handle(1, ...text('🪐'))
      assert.equal(view().getUint8(string), 0)
      assert.equal(view().getUint8(string + 4), 1)
      assert.equal(readText(string + 8), '✓🪐')
      e.cabi_post_handle(string)
      for (let i = 0; i < 3000; ++i) {
        const rows = alloc(64, 8)
        row(rows, BigInt(i), 'α🙂', [i, -2])
        row(rows + 32, -4n, 'b', [])
        const result = e.handle(2, rows, 2)
        assert.equal(view().getUint8(result), 0)
        assert.equal(view().getUint8(result + 4), 2)
        assert.equal(read(result + 12), 2)
        const base = read(result + 8)
        assert.deepEqual(readRow(base), [1, BigInt(i), 'α🙂!', [i, -2, 17]])
        assert.deepEqual(readRow(base + 32), [1, -4n, 'b', []])
        e.cabi_post_handle(result)
      }
      const error = e.relay(1, ...text('error'))
      assert.equal(view().getUint8(error), 1)
      assert.equal(readText(error + 4), 'error')
      e.cabi_post_relay(error)
      assert.ok(e.memory.buffer.byteLength < 524288)
    }
  })
}

if (backends.includes('direct')) {
  test('direct host imports lower joined lanes and records, lift nested replies and reclaim scratch', t => {
    for (const features of ['none', 'bulk-memory']) {
      let selected = 0, seen = 0
      const host = {
        echo(ptr, n, out) {
          const label = decode(ptr, n)
          const [start, size] = text(label + '!')
          write(out, start)
          write(out + 4, size)
        },
        send(tag, ptr, n, out) {
          assert.equal(out % 4, 0)
          if (!tag) {
            assert.deepEqual([ptr, n], [0, 0])
            view().setUint8(out, 1)
            const [start, size] = text('idle')
            write(out + 4, start)
            write(out + 8, size)
            return
          }
          assert.equal(tag, 2)
          assert.equal(n, 1)
          assert.deepEqual(readRow(ptr), [1, -7n, 'in', [2, 4]])
          const payload = alloc(32, 8)
          row(payload, 42n, 'α🙂', [9, -8])
          view().setUint8(out, 0)
          view().setUint8(out + 4, 2)
          write(out + 8, payload)
          write(out + 12, 1)
        },
        choose(tag, bits) {
          assert.equal(tag, selected)
          assert.equal(bits, [0x00000000bf800000n, -17n, 0x3ff0000000000000n][tag])
          return tag
        },
        first(input, out) {
          assert.equal(input % 8, 0)
          assert.equal(out % 8, 0)
          for (let i = 0; i < 3; ++i) assert.deepEqual(readRow(input + i * 32), [1, BigInt(i), 'v' + i, [i]])
          row(out, 3n, 'result', [1, 2, 3])
        },
        check(ptr, n) { return decode(ptr, n) === 'y' },
        mark(n) { return n + 1 },
        notify(ptr, n) {
          assert.equal(n, 3)
          assert.equal(read(ptr), ++seen)
          write(ptr, 0) // modifying a wire copy cannot mutate the caller's array
        }
      }
      const api = canonical(t, features, 'direct_imports.te', {test: host})
      const { e, alloc, text, read, write, view, readText, row, readRow } = api
      const decoder = new TextDecoder('utf8', { fatal: true })
      const decode = (ptr, n) => decoder.decode(new Uint8Array(e.memory.buffer, ptr, n))
      const input = '🙂'.repeat(17000)
      const output = e.echo(...text(input))
      assert.equal(readText(output), input + '!')
      e.cabi_post_echo(output)
      assert.equal(e.scalar(8), 9)
      assert.equal(e.verify(...text('y')), 1)
      assert.equal(e.verify(...text('n')), 0)
      for (const bits of [0xbf800000n, -17n, 0x3ff0000000000000n]) {
        assert.equal(e.state(selected, bits), selected)
        ++selected
      }
      const error = e.transform(0, 0, 0)
      assert.equal(view().getUint8(error), 1)
      assert.equal(readText(error + 4), 'idle')
      e.cabi_post_transform(error)
      const payload = alloc(32, 8)
      row(payload, -7n, 'in', [2, 4])
      const ok = e.transform(2, payload, 1)
      assert.equal(view().getUint8(ok), 0)
      assert.equal(view().getUint8(ok + 4), 2)
      assert.equal(read(ok + 12), 1)
      assert.deepEqual(readRow(read(ok + 8)), [1, 42n, 'α🙂', [9, -8]])
      e.cabi_post_transform(ok)
      const batch = alloc(96, 8)
      for (let i = 0; i < 3; ++i) row(batch + i * 32, BigInt(i), 'v' + i, [i])
      const head = e.head(batch)
      assert.deepEqual(readRow(head), [1, 3n, 'result', [1, 2, 3]])
      e.cabi_post_head(head)
      const saved = text('y')
      assert.equal(e.repeat(10000), 40001)
      assert.equal(seen, 10000)
      assert.equal(e.verify(...saved), 1)
    }
  })

  test('direct canonical import aliases share one checked adapter', t => {
    const code = `@wasm(backend: "direct", primary: "export")
import native fn countA(s: string): i32 from "wasm/text" as "count";
import native fn countB(s: string): i32 from "wasm/text" as "count";

export native fn total(): i32 {
    const a = unsafe countA("été");
    const b = unsafe countB("🚀");
    return a + b;
}`
    const seen = []
    let lookups = 0
    const guest = localCalls(t, 'direct', code, ['--memory-check', '--wasm-features', 'none'], {
      text: {
        get count() {
          lookups++
          return (ptr, length) => {
            seen.push(new TextDecoder().decode(new Uint8Array(guest.memory.buffer, ptr, length)))
            return length
          }
        }
      }
    })
    assert.equal(lookups, 1)
    assert.equal(guest.total(), 9)
    assert.equal(guest.total(), 9)
    assert.deepEqual(seen, ['été', '🚀', 'été', '🚀'])
  })

  test('direct uses a host result area even when every public export is scalar', t => {
    const code = `@wasm(backend: "direct", primary: "export")
      import native fn fetch(n: i32): string from "wasm/test" as "fetch";
      export native fn size(n: i32): i32 {
        const value = unsafe fetch(n);
        return value.length;
      }`
    const e = localCalls(t, 'direct', code, [], {test: {
      fetch(n, out) {
        const bytes = new TextEncoder().encode('🙂'.repeat(n))
        const data = e.cabi_realloc(0, 0, 1, bytes.length)
        new Uint8Array(e.memory.buffer, data, bytes.length).set(bytes)
        const view = new DataView(e.memory.buffer)
        view.setUint32(out, data, true)
        view.setUint32(out + 4, bytes.length, true)
      }
    }})
    assert.deepEqual(Object.keys(e).sort(), ['cabi_realloc', 'memory', 'size'])
    for (const n of [0, 2, 10000, 1, 42000, 0]) assert.equal(e.size(n), n * 2)
  })

  test('direct validates host results before exposing them to the guest', t => {
    let mode = 'valid', stale
    const trap = fn => assert.throws(fn, WebAssembly.RuntimeError)
    const host = {
      echo(ptr, n, out) {
        trap(() => e.scalar(7))
        trap(() => e.echo(ptr, n))
        trap(() => e.cabi_realloc(ptr, n, 1, n + 1))
        if (mode === 'stale') return writePair(out, stale, 1)
        if (mode === 'argument') return writePair(out, ptr, n)
        if (mode === 'outside') return writePair(out, 0xfffffffc, 8)
        if (mode === 'utf8') return writePair(out, ...bytes(new Uint8Array([0xed, 0xa0, 0x80])))
        const initial = alloc(1)
        view().setUint8(initial, 65)
        const p = e.cabi_realloc(initial, 1, 1, 2)
        view().setUint8(p + 1, 66)
        stale = p
        writePair(out, p, mode === 'length' ? 3 : 2)
      },
      send(tag, ptr, count, out) { view().setUint8(out, 3) },
      choose() { return 256 },
      check() { return 2 },
      mark(n) { return n },
      first() {},
      notify() {}
    }
    const { e, text, alloc, view, write, bytes, readText } = canonical(t, 'none', 'direct_imports.te', {test: host})
    const writePair = (out, ptr, n) => { write(out, ptr); write(out + 4, n) }
    const valid = () => {
      mode = 'valid'
      const out = e.echo(...text('x'))
      assert.equal(readText(out), 'AB')
      e.cabi_post_echo(out)
    }
    valid()
    for (const invalid of ['stale', 'argument', 'outside', 'length', 'utf8']) {
      mode = invalid
      trap(() => e.echo(...text('x')))
      valid()
    }
    trap(() => e.state(1, 2n))
    trap(() => e.verify(...text('x')))
    trap(() => e.transform(0, 0, 0))
    valid()
  })

  test('direct rejects malformed canonical buffers, stale handles and double post-return', t => {
    const { e, alloc, bytes, text, numbers, read, write, view, readText, row } = canonical(t)
    const trap = fn => assert.throws(fn, WebAssembly.RuntimeError)
    for (const [ptr, count] of [[-1, 1], [0, 1], [8, 7], [0, -1], [0, 0x7fffffff], [0x7fffffff, -2]]) {
      trap(() => e.echo(ptr, count))
    }
    for (const invalid of [[0x80], [0xc0, 0x80], [0xe0, 0x80, 0x80], [0xed, 0xa0, 0x80],
      [0xf4, 0x90, 0x80, 0x80], [0xf0, 0x90, 0x80], [0xe1, 0x41, 0x80], [0xf5, 0x80, 0x80, 0x80]]) {
      trap(() => e.echo(...bytes(new Uint8Array(invalid))))
    }
    for (const units of [[0xd800], [0xdc00], [0xd800, 0x61], [0xd800, 0xdfff, 0xdfff]]) {
      trap(() => e.text(...bytes(new Uint16Array(units), 2)))
    }
    for (const a of [0, 3, 6, 16, -1]) trap(() => alloc(8, a))
    for (const n of [-1, 1048576, 2147483647]) trap(() => alloc(n))
    const old = alloc(4, 4)
    write(old, 0x44332211)
    trap(() => e.cabi_realloc(old, 2, 4, 8))
    const grown = e.cabi_realloc(old, 4, 4, 8)
    assert.equal(read(grown), 0x44332211)
    trap(() => e.cabi_realloc(old, 4, 4, 8))
    const smaller = e.cabi_realloc(grown, 8, 4, 4)
    assert.equal(read(smaller), 0x44332211)
    assert.equal(e.cabi_realloc(smaller, 4, 4, 0), 0)
    trap(() => e.cabi_realloc(smaller, 4, 4, 0))
    let expanding = alloc(16, 8)
    write(expanding, 0x12345678)
    for (let previous = 16; previous <= 262144; previous *= 2) {
      const next = e.cabi_realloc(expanding, previous, 8, previous * 2)
      assert.equal(next, expanding)
      assert.equal(read(next), 0x12345678)
      assert.equal(read(next + previous), 0)
      expanding = next
    }
    assert.equal(e.cabi_realloc(expanding, 524288, 8, 0), 0)
    const [a] = text('a')
    const [b] = text('b')
    trap(() => e.units(a, b - a + 1))
    trap(() => e.units(a, 1))
    trap(() => e.numbers(alloc(8, 4) + 1, 1))
    trap(() => e.fixed(...numbers([1, 2])))
    for (const tag of [-1, 3, 256, 0x7fffffff]) {
      trap(() => e.state(tag))
      trap(() => e.handle(tag, 0, 0))
    }
    trap(() => e.nullable(2, 0, 0))
    const malformed = alloc(32, 8)
    row(malformed, 1n, 'x', [1, 2])
    view().setUint8(malformed, 2)
    trap(() => e.handle(2, malformed, 1))
    const nested = alloc(32, 8)
    row(nested, 1n, 'x', [1, 2])
    write(nested + 28, 0x40000001)
    trap(() => e.handle(2, nested, 1))
    const [s, l] = text('after traps')
    assert.equal(e.scalar(10), 11)
    const result = e.echo(s, l)
    trap(() => e.cabi_post_text(result))
    trap(() => e.cabi_post_echo(result + 8))
    trap(() => e.echo(0, 0))
    trap(() => alloc(16))
    trap(() => e.scalar(1))
    assert.equal(readText(result), 'after traps')
    e.cabi_post_echo(result)
    trap(() => e.cabi_post_echo(result))
    assert.equal(e.units(...text('done')), 4)
  })
}

if (backends.includes('direct')) {
  test('direct composes a typed host import with a WIT provider without clang or WASI', {
    skip: !(process.env.WASM_TOOLS && process.env.TEYRA_WASMTIME) && 'needs wasm-tools and Wasmtime'
  }, t => {
    const { source } = project(t)
    const cwd = join(source, '..')
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0', TEYRA_CLANG: join(cwd, 'missing-clang') }
    delete env.WASI_SDK_PATH
    copyFileSync(new URL('direct_service.te', valueFixtures), source)
    copyFileSync(new URL('direct_service.wit', valueFixtures), join(cwd, 'service.wit'))
    execFileSync(compiler, ['component', 'build', 'main.te', '--wit', 'service.wit', '--world', 'guest',
      '--wasm-backend', 'direct', '--prod', '-o', 'guest.wasm'], { cwd, env, timeout: 90000 })
    // One small call suffices. The provider returns its input in its own
    // memory, requiring the component adapter to allocate in guest memory.
    writeFileSync(join(cwd, 'provider.wat'), `(module
      (memory (export "memory") 1)
      (func (export "cabi_realloc") (param i32 i32 i32 i32) (result i32) i32.const 64)
      (func (export "test:strings/service#echo") (param i32 i32) (result i32)
        i32.const 0 local.get 0 i32.store
        i32.const 4 local.get 1 i32.store
        i32.const 0))`)
    const tools = (...args) => execFileSync(env.WASM_TOOLS, args, { cwd, env, timeout: 30000 })
    tools('component', 'embed', 'service.wit', 'provider.wat', '--world', 'provider', '-o', 'embedded.wasm')
    tools('component', 'new', 'embedded.wasm', '-o', 'provider.wasm')
    if (env.TEYRA_WAC) {
      execFileSync(compiler, ['component', 'plug', 'guest.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm'],
        { cwd, env, timeout: 30000 })
    } else {
      tools('compose', 'guest.wasm', '-d', 'provider.wasm', '-o', 'linked.wasm')
    }
    tools('validate', 'linked.wasm')
    const value = execFileSync(env.TEYRA_WASMTIME, ['run', '-C', 'cache=n', '--invoke',
      'greet("Ada🙂")', 'linked.wasm'], { cwd, env, encoding: 'utf8', timeout: 30000 })
    assert.equal(value.trim(), '"Hello Ada🙂"')
  })

  test('direct core value exports lift into an executable WIT component without a native toolchain', {
    skip: !(process.env.WASM_TOOLS && process.env.TEYRA_WASMTIME) && 'needs wasm-tools and Wasmtime'
  }, t => {
    const { source } = project(t)
    const cwd = join(source, '..')
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0', TEYRA_CLANG: join(cwd, 'missing-clang') }
    delete env.WASI_SDK_PATH
    copyFileSync(new URL('direct_abi.te', valueFixtures), source)
    copyFileSync(new URL('direct_abi.wit', valueFixtures), join(cwd, 'values.wit'))
    execFileSync(compiler, ['component', 'build', 'main.te', '--wit', 'values.wit', '--world', 'api',
      '--wasm-backend', 'direct', '--prod', '-o', 'component.wasm'], { cwd, env, timeout: 90000 })
    execFileSync(env.WASM_TOOLS, ['validate', 'component.wasm'], { cwd, env })
    for (const [input, expected] of [
      ['echo("a🙂b")', '"a🙂b"'],
      ['units("a🙂b")', '4'],
      ['nullable(some("😎"))', 'some("😎")'],
      ['nullable(none)', 'none'],
      ['choice(small(1.5))', 'small(1.5)'],
      ['choice(large(1.25))', 'large(1.25)'],
      ['choice(integer(-5))', 'integer(-5)'],
      ['state(waiting)', 'waiting'],
      ['numbers([1,-5,9])', '[5, -5, 9, 42]'],
      ['digest({active:true,id:2,name:"x",values:[1,2]})', '6'],
      ['batch({a:{active:true,id:2,name:"b",values:[]},b:{active:false,id:3,name:"ß",values:[0]},' +
        'c:{active:false,id:4,name:"🙂",values:[1,2]}})', '17'],
      ['handle(idle)', 'err("idle")'],
      ['handle(label("code"))', 'ok(label("✓code"))'],
      ['handle(data([{active:true,id:3,name:"β",values:[4,5]}]))',
        'ok(data([{active: true, id: 3, name: "β!", values: [4, 5, 17]}]))'],
      ['relay(err("gone"))', 'err("gone")']
    ]) {
      const value = execFileSync(env.TEYRA_WASMTIME, ['run', '-C', 'cache=n', '--invoke', input, 'component.wasm'],
        { cwd, env, encoding: 'utf8', timeout: 30000 })
      assert.equal(value.trim(), expected, input)
    }
  })
}

if (backends.includes('direct')) {
  test('direct runs standard string and array algorithms alongside an independent named memory', t => {
    const { e, text, numbers, readText, readNumbers, list, readStrings, view } =
      canonical(t, 'bulk-memory', 'direct_std.te')
    const journal = new Uint8Array(e.journal.buffer)
    journal.fill(0xa5)
    const returned = (name, read, ...args) => {
      const p = e[name](...args)
      try { return read(p) } finally { e['cabi_post_' + name](p) }
    }
    const large = 'a'.repeat(8192) + 'b'
    for (const [input, pattern] of [
      ['α🙂aba🙂', '🙂'], ['a\0b\0c', '\0'], ['α🙂', ''], ['', 'x'], ['', ''],
      ['aaaa', 'aaaaa'], ['aaaaa', 'aa'], [large, 'a'.repeat(62) + 'b'], [large, 'z']
    ]) {
      for (const start of [-2147483648, -3, 0, 1, 2, input.length - 1, input.length, 2147483647]) {
        const result = returned('search', readNumbers, ...text(input), ...text(pattern), start)
        assert.deepEqual(result, [
          input.indexOf(pattern, start), input.lastIndexOf(pattern, start), +input.includes(pattern, start),
          +input.startsWith(pattern, start), +input.endsWith(pattern, start), input.indexOf(pattern), input.lastIndexOf(pattern)
        ])
      }
    }
    for (const input of ['', 'ab\0c', 'αβγδ']) {
      for (const [a, b] of [[0, 0], [1, 3], [3, 1], [0, -1], [-2, 9], [-9, -12]]) {
        const result = returned('ranges', readStrings, ...text(input), a, b)
        assert.deepEqual(result, [input.slice(a, b), input.substring(a, b), input.slice(a), input.substring(b), input])
      }
    }
    for (const input of ['  hi~x::β  ', '🚀\0🙂', 'a::b::c', '']) {
      assert.equal(returned('clean', readText, ...text(input), ...text('::')),
        input.trim().replaceAll('~', '·').split('::').join('|').padStart(12, '_').padEnd(16, '?'))
      assert.equal(returned('recode', p => {
        assert.equal(view().getUint8(p), 0)
        return readText(p + 4)
      }, ...text(input)), input)
    }
    for (const items of [[], ['a'], ['b', 'α', 'a', 'α', 'a', '🙂']]) {
      for (const start of [-9, -1, 0, 1, 4, 99]) {
        const needle = 'α'
        const expected = ['^', '!', ...items, needle]
        const message = [expected.indexOf(needle, start), expected.lastIndexOf(needle, start), expected.includes(needle, start)].join('/')
        expected.push(...expected.slice(1, -1), message)
        assert.deepEqual(returned('edits', readStrings, ...list(items, text), ...text(needle), start), expected)
        assert.equal(returned('indexed', readText, ...list(items, text), start),
          items.at(start) ?? '#' + start + '/' + items.length)
      }
    }
    for (const values of [[], [1, 2, 3], [20, -42, 60, -75]]) {
      const copy = [...values, 7, 1, 2, 3]
      copy.push(copy.shift())
      copy.reverse().copyWithin(1, 0, copy.length - 2).fill(7, 1, 3)
      assert.deepEqual(returned('rearrange', readNumbers, ...numbers(values), 7),
        copy.concat(values).map(n => n + 2))
    }
    assert.ok(journal.every(byte => byte === 0xa5))
    const rows = [[], [1], [-7, -3, 4], [], [42]]
    assert.deepEqual(returned('flatten', readNumbers, ...list(rows, numbers)), rows.flat())
    assert.equal(e.journalCount(), 5)
    assert.ok(journal.every((byte, at) => at >= 4 && at < 8 || byte === 0xa5))
  })
}

if (backends.includes('direct')) {
  test('direct validates canonical boundary types before generating code', t => {
    const { source, command } = project(t)
    for (const [body, flags, diagnostic] of [
      ['export native fn echo(s:string):string=>s;', ['--wasm-primary', 'private'], /primary export/],
      ['export native fn cabi_realloc(s:string):string=>s;', [], /cabi_realloc/],
      ['export native fn cabi_post_echo(s:string):string=>s;', [], /cabi_post/],
      ['export native fn echo(n:i128):i128=>n;', [], /unsupported direct WebAssembly parameter/],
      ['struct Pair { value:u128; } export native fn echo(n:Pair):Pair=>n;', [], /unsupported direct WebAssembly boundary/],
      ['import native fn take(v:i128):i32 from "wasm/example" as "take"; ' +
        'export native fn sample():i32=>0;', [], /unsupported direct WebAssembly boundary/],
      ['struct Vault { private secret: string; } export native fn reveal(v: Vault): Vault => v;', [], /private record fields/],
      ['export native fn tags(v:i32|bool|string):i32|bool|string=>v;', [], /nullable unions/],
      ['import native fn take(v:string):i32 from "wasm/example" as "take"; ' +
        'export native fn sample():i32=>unsafe take("a");', ['--wasm-primary', 'private'], /primary export/],
      ['struct Vault { private secret:string; } ' +
        'import native fn take(v:Vault):string from "wasm/example" as "take"; ' +
        'export native fn sample():i32=>0;', [], /private record fields/],
      ['import native fn take(v:&string):i32 from "wasm/example" as "take"; ' +
        'export native fn sample():i32=>0;', [], /by-value/],
      ['import native fn take(v:string):i32|bool|string from "wasm/example" as "take"; ' +
        'export native fn sample():i32=>0;', [], /nullable unions/],
    ]) {
      writeFileSync(source, '@wasm(backend:"direct")\n' + body)
      for (const mode of ['check', 'build']) {
        const result = command('direct', [mode, ...args, ...flags, ...(mode === 'build' ? ['-o', 'out.wasm'] : [])])
        assert.equal(result.status, 1, body)
        assert.match(result.stderr, diagnostic)
      }
    }
  })
}

for (const backend of backends) {
  test(backend + ' keeps lexical environments alive across returned callbacks and standard collection algorithms', t => {
    const source = readFileSync(new URL('direct_callbacks.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (let seed = -128; seed <= 128; ++seed) {
      assert.equal(e.call(seed), seed + 1)
      assert.equal(e.composed(seed), 2 * seed + 15)
      assert.equal(e.branch(seed), seed < 0 ? seed + 1 : seed * 2)
      assert.equal(e.callbacks(seed), 4 * seed + 4)
      assert.equal(e.indices(seed), 6 * seed + 16)
      const sorted = [seed, -5, 9, 0].sort((a, b) => a - b)
      assert.equal(e.sorted(seed), sorted[0] * 100 + sorted[1] * 10 + sorted[3])
      assert.equal(e.rows(seed), seed + (seed <= 4 ? 128 : 238))
      assert.equal(e.captured(seed), 11 * seed + 13)
      assert.equal(e.snapshot(seed), 111 * seed + 2012)
      assert.equal(e.update(seed), seed + 709)
      assert.equal(e.factory(seed), seed + 13)
      assert.equal(e.positions(seed), seed + 12)
      assert.equal(e.sortedText(seed), seed + 321)
    }
    assert.equal(e.repeated(10000), 50005000)
  })
}

for (const backend of backends) {
  test(backend + ' preserves wrapped u64 arithmetic and SameValueZero key equality', t => {
    const source = readFileSync(new URL('direct_keys.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    const words = [0n, 1n, -1n, -2n, 1n << 32n, 1n << 63n, (1n << 63n) + 1n]
    for (const a of words) for (const b of words) {
      assert.equal(e.addBits(a, b), BigInt.asIntN(64, a + b))
      assert.equal(e.equalBits(a, b), +(a === b))
    }
    for (const a of [-128, -1, 0, 1, 127]) for (const b of [-128, -1, 0, 1, 127]) {
      assert.equal(e.equalInteger(a, b), +(a === b))
      assert.equal(e.equalByte(a, b), +(a === b))
      assert.equal(e.equalBoolean(+(a > 0), +(b > 0)), +((a > 0) === (b > 0)))
    }
    const floats = [0, -0, NaN, Infinity, -Infinity, 1, 1 + 2 ** -32, -2, Number.MIN_VALUE]
    const equal = (a, b) => +(a === b || (Number.isNaN(a) && Number.isNaN(b)))
    for (const a of floats) for (const b of floats) {
      assert.equal(e.equalDouble(a, b), equal(a, b))
      assert.equal(e.equalFloat(a, b), equal(Math.fround(a), Math.fround(b)))
    }
    const bits = new DataView(new ArrayBuffer(8))
    bits.setBigUint64(0, 0xfff800abc0000001n)
    floats.push(bits.getFloat64(0), -0.125, 2 ** -149, Number.MAX_VALUE)
    for (const n of floats) for (const seed of [[0n, 0n], [1n, 2n], [-1n, 1n << 63n]]) {
      bits.setFloat64(0, n === 0 ? 0 : n)
      const wide = Number.isNaN(n) ? 0x7ff8000000000000n : bits.getBigUint64(0)
      assert.equal(e.doubleHash(n, ...seed), e.byBytes(wide, 8, ...seed))
      bits.setFloat32(0, Math.fround(n) === 0 ? 0 : n)
      const narrow = Number.isNaN(n) ? 0x7fc00000n : BigInt(bits.getUint32(0))
      assert.equal(e.singleHash(n, ...seed), e.byBytes(narrow, 4, ...seed))
    }
    for (const seed of [[0n, 0n], [1n, 2n], [-1n, 1n << 63n]]) {
      for (const n of [...Array(18).keys(), 31, 63, 64, 65, 127, 128, 129, 256, 513]) {
        assert.equal(e.textKey(n, 0, ...seed), e.textKey(n, 1, ...seed))
      }
      for (const bits of [8, 16, 32, 64]) {
        const min = -(1n << BigInt(bits - 1))
        for (const n of [min, -1n, 0n, 1n, -min - 1n]) {
          const expected = e.byBytes(n, bits / 8, ...seed)
          assert.equal(e['signed' + bits](bits === 64 ? n : Number(n), ...seed), expected)
          if (bits === 64) assert.equal(e.unsigned64(n, ...seed), expected)
        }
      }
      for (const b of [0, 1]) assert.equal(e.boolKey(b, ...seed), e.byBytes(BigInt(b), 1, ...seed))
      assert.equal(e.emptyKey(...seed), e.byBytes(0n, 0, ...seed))
    }
    assert.equal(e.equalText(0), 1)
    assert.equal(e.equalText(1), 0)
  })
}

if (backends.includes('direct')) {
  for (const [relative, call] of [
    ['text/index.te', '=> codeUnit(text,index);'],
    ['internal/text_access.te', '=>textCodeUnitPrimitive(text,index);']
  ]) {
    test('direct respects an SDK override of scalar key text access in ' + relative, t => {
      const { source, path, command } = project(t)
      copyFileSync(new URL('direct_keys.te', valueFixtures), source)
      const root = join(dirname(source), 'std')
      cpSync(fileURLToPath(new URL('../../std/', import.meta.url)), root, {
        recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p))
      })
      const target = join(root, relative)
      const original = readFileSync(target, 'utf8')
      assert.equal(original.split(call).length, 2)
      writeFileSync(target, original.replace(call, '=> Ok(23);'))
      const result = command('direct', ['build', ...args, '--prod', '-o', 'out.wasm'], {
        TEYRA_STD_SOURCE_DIR: root, TEYRA_STD_BUNDLE: undefined, TEYRA_STD_MANIFEST: undefined
      })
      assert.equal(result.status, 0, result.error?.message ?? result.stderr)
      const e = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(path))).exports
      assert.equal(e.textKey(1, 0, 4n, 5n), e.byBytes(23n, 2, 4n, 5n))
      assert.equal(e.signed32(-17, 4n, 5n), e.byBytes(-17n, 4, 4n, 5n))
    })
  }

  test('direct indexes wide record views in declaration order on MVP', t => {
    const names = Array.from({ length: 256 }, (_, i) => 'f' + i)
    const fields = names.map(key => key + ': int;').join(' ')
    const values = names.map((key, i) => key + ': n + ' + i).reverse().join(', ')
    const e = localCalls(t, 'direct', `@wasm(backend: "direct")
struct Wide { ${fields} }
export native fn pick(n: int, i: int): int {
    const row = new Wide { ${values} };
    const items = row.values();
    return items[i];
}`, ['--wasm-features', 'none'])
    for (let i = 0; i < names.length; i++) assert.equal(e.pick(-37, i), i - 37)
  })

  for (const width of [32, 33]) {
    test('direct record keys preserve literal tags and iteration order at width ' + width, t => {
      const names = Array.from({ length: width }, (_, i) => (i % 2 ? 'a' : 'z') + (width - i))
      const fields = names.map(key => key + ': int[];').join(' ')
      const values = names.map((key, i) => key + ': [n + ' + i + ']').reverse().join(', ')
      const e = localCalls(t, 'direct', `@wasm(backend: "direct")
import { liveAllocationCount } from "std/testing";
struct Row { ${fields} }
export native fn pick(n: int, i: int): int {
    const row = new Row { ${values} };
    const keys = row.keys();
    const expected: string[] = ${JSON.stringify(names)};
    const key: string = keys[i];
    if keys.length != expected.length || key != expected[i] { return -100000; }
    const entries = row.entries();
    const entryKey: string = entries[i].key;
    if entryKey != key || entries[i].value[0] != row[keys[i]][0] { return -200000; }
    return row[keys[i]][0];
}
export native fn weighted(n: int): int {
    const row = new Row { ${values} };
    let weight = 1;
    let sum = 0;
    for key in row {
        sum += weight * row[key][0];
        weight += 1;
    }
    return sum;
}
export native fn live(): u64 => liveAllocationCount();
`, ['--memory-check', '--wasm-features', 'none'])
      const live = e.live()
      for (const seed of [-37, 9]) {
        let sum = 0
        for (let i = 0; i < width; i++) {
          assert.equal(e.pick(seed, i), seed + i)
          sum += (i + 1) * (seed + i)
        }
        assert.equal(e.weighted(seed), sum)
      }
      assert.equal(e.live(), live)
    })
  }

  for (const width of [8, 64]) {
    test('direct record spread remaps ' + width + ' fields and drops shadowed owners on MVP', t => {
      const names = Array.from({ length: width }, (_, i) => 'f' + i)
      const tags = names.map((_, i) => 'M' + i).join(', ')
      const fields = names.map(key => key + ': int;').join(' ')
      const reversed = names.slice(1).reverse().map(key => key + ': int;').join(' ')
      const values = names.map((key, i) => key + ': n + ' + i).reverse().join(', ')
      const last = width - 1
      const e = localCalls(t, 'direct', `@wasm(backend: "direct")
import { clone } from "std/memory";
import { liveAllocationCount } from "std/testing";

enum Mode { ${tags} }
struct Input {
    first: int[]; tag: Mode; apply: fn(int): int;
    ${fields}
    tail: int[];
}
struct Output {
    tail: int[]; extra: int[];
    ${reversed}
    f0: int | null; apply: fn(int): int; tag: Mode; first: int[];
}
fn row(n: int): Input {
    const bias = [n + 10];
    return new Input {
        tail: [n + 20], ${values},
        apply: x => x + bias[0], tag: Mode.M${last}, first: [n + 30]
    };
}
export native fn project(n: int): int {
    const original = row(n);
    let item = new Output {
        tail: [-1], ...row(n - 1), ...clone(original),
        first: [n + 200], extra: [n + 300], f1: n + 600
    };
    item.tail[0] += 3;
    if original.tail[0] != n + 20 || original.first[0] != n + 30
        || (item.f0 ?? -10000) != n || item.tag != Mode.M${last} { return -100000; }
    return item.apply(item.f1) + item.tail[0] + item.first[0] + item.extra[0] + item.f${last};
}
export native fn live(): u64 => liveAllocationCount();
`, ['--memory-check', '--wasm-features', 'none'])
      const live = e.live()
      for (let i = -64; i <= 64; i++) assert.equal(e.project(i), 6 * i + 1132 + width)
      assert.equal(e.live(), live)
    })
  }

  test('direct skips private fields when retaining managed record views from another module', t => {
    const { source, path, command } = project(t)
    const names = Array.from({ length: 40 }, (_, i) => 'f' + i)
    writeFileSync(join(dirname(source), 'model.te'), `
export struct Row {
    z: int[];
    private hidden: int[];
    a: int[];
    private version: int;
    end: int[];
}
export fn row(n: int): Row => new Row {
    end: [n + 3], version: 1, a: [n + 2], hidden: [99], z: [n + 1]
};
export struct Wide {
    private hidden: int[];
    ${names.map(key => key + ': int;').join(' ')}
}
export fn wide(n: int): Wide => new Wide {
    ${names.map((key, i) => key + ': n + ' + i).reverse().join(', ')}, hidden: [99]
};
`)
    writeFileSync(source, `@wasm(backend: "direct")
import { row, wide } from "./model";
import { liveAllocationCount } from "std/testing";

export native fn project(n: int): int {
    const values = row(n).values();
    const entries = row(n + 1).entries();
    if values.length != 3 || entries.length != 3 { return -1; }
    let total = 0;
    for (let i = 0; i < 3; i += 1) {
        total = 10 * total + values[i][0] + entries[i].value[0];
    }
    return total;
}
export native fn pick(n: int, i: int): int {
    const record = wide(n);
    const fields = record.values();
    const keys = record.keys();
    if fields.length != ${names.length} || keys.length != fields.length
        || record[keys[i]] != fields[i] { return -100000; }
    return fields[i];
}
export native fn live(): u64 => liveAllocationCount();
`)
    const built = command('direct', ['build', ...args, '--prod', '--memory-check',
      '--wasm-features', 'none', '-o', 'out.wasm'])
    assert.equal(built.status, 0, built.error?.message ?? built.stderr)
    if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', '--features=mvp', path])
    const e = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(path))).exports
    const live = e.live()
    for (let i = -64; i <= 64; i++) assert.equal(e.project(i), i * 222 + 357)
    for (let i = 0; i < names.length; i++) assert.equal(e.pick(-17, i), i - 17)
    assert.equal(e.live(), live)
  })

  test('direct respects an SDK override of scalar key hashing', t => {
    const { source, path, command } = project(t)
    copyFileSync(new URL('direct_keys.te', valueFixtures), source)
    const root = join(dirname(source), 'std')
    cpSync(fileURLToPath(new URL('../../std/', import.meta.url)), root, {
      recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p))
    })
    const hash = join(root, 'hash', 'index.te')
    const original = readFileSync(hash, 'utf8')
    const overlay = original.replace('=> _hashScalar(value,key);', '=> hashBytes([u8(23)],key);')
    assert.notEqual(overlay, original)
    writeFileSync(hash, overlay)
    const result = command('direct', ['build', ...args, '--prod', '-o', 'out.wasm'], {
      TEYRA_STD_SOURCE_DIR: root, TEYRA_STD_BUNDLE: undefined, TEYRA_STD_MANIFEST: undefined
    })
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    const e = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(path))).exports
    assert.equal(e.textKey(17, 0, 4n, 5n), e.byBytes(23n, 1, 4n, 5n))
    assert.equal(e.signed32(-17, 4n, 5n), e.byBytes(23n, 1, 4n, 5n))
    for (const n of [NaN, -0, 1.25]) {
      assert.equal(e.singleHash(n, 4n, 5n), e.byBytes(23n, 1, 4n, 5n))
      assert.equal(e.doubleHash(n, 4n, 5n), e.byBytes(23n, 1, 4n, 5n))
    }
  })
}

for (const backend of backends) {
  test(backend + ' projects any checked KeyOf literal tag to a retained string', t => {
    const e = localCalls(t, backend, `@wasm(backend: "direct")
    import { KeyOf } from "std/types";
    import { liveAllocationCount } from "std/testing";

    struct Entry { label: string; count: int; id: int; }
    fn key<T>(input: KeyOf<T>): KeyOf<T> => input;
    fn select(index: int): string {
        if index == 0 { return key<Entry>("count"); }
        if index == 1 { return key<Entry>("label"); }
        return key<Entry>("id");
    }
    export native fn compare(n: int): int {
        const value = select(n);
        if value == "count" { return 0; }
        if value == "label" { return 1; }
        if value == "id" { return 2; }
        return -1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `, ['--memory-check', '--wasm-features', 'none'])
    for (let n = 0; n < 1002; n++) {
      assert.equal(e.compare(n % 3), n % 3)
      assert.equal(e.live(), 0n)
    }
  })

  test(backend + ' dispatches generic operators, compound writes and membership like checked calls', t => {
    const source = readFileSync(new URL('direct_operators.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (let n = -32; n <= 32; ++n) {
      assert.equal(e.ordered(n), n * 9 - 5)
      assert.equal(e.membership(n), n + 9)
    }
    assert.equal(e.compound(500), 502)
  })

  test(backend + ' maps fields through closures and typed record methods in checked field order', t => {
    const source = readFileSync(new URL('direct_field_maps.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (let n = -32; n <= 32; ++n) {
      assert.equal(e.mixed(n), n + 3)
      assert.equal(e.mapped(n), 11 * n + 34)
    }
    assert.equal(e.repeat(5000), 5000 * 37)
  })

  test(backend + ' iterates record views in checked key order and lowers terminal match expressions', t => {
    const source = readFileSync(new URL('direct_views.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    const text = 'A🙂B'
    for (let n = -128; n <= 128; ++n) {
      assert.equal(e.text(n), n < 0 || n >= text.length ? -1 : text.charCodeAt(n))
      assert.equal(e.views(n), 111 * n + 231)
      assert.equal(e.names(n), n + 122)
      assert.equal(e.mixed(n), 2 * n + 4)
    }
    assert.equal(e.loop(10000), 40000)
  })

  test(backend + ' preserves custom Map and Set semantics through collisions, removal, cloning and iteration', t => {
    const source = readFileSync(new URL('direct_maps.te', valueFixtures), 'utf8')
    const e = localCalls(t, backend, source)
    for (let n = -32; n <= 32; ++n) {
      assert.equal(e.collisions(n), 3 * n + 31110)
      assert.equal(e.arrays(n), 4 * n + 13)
      assert.equal(e.order(n), n + 132)
      assert.equal(e.sets(n), 11 * n + 12)
    }
    assert.equal(e.repeat(5000), 20000)
  })
}

if (backends.includes('direct')) {
  test('direct separates owned copies and keeps scoped shared access and weak lifetimes sound', t => {
    const source = readFileSync(new URL('direct_memory.te', valueFixtures), 'utf8')
    const e = localCalls(t, 'direct', source)
    for (let n = -128; n <= 128; ++n) {
      assert.equal(e.box(n), 2 * n + 36)
      assert.equal(e.optional(n), 2 * n + 11)
      assert.equal(e.shared(n), 3 * n + 4)
      assert.equal(e.handles(n), n + 1)
      assert.equal(e.reuse(n), n + 2)
      assert.equal(e.other(n), 7 * n + 14)
      assert.equal(e.moved(n), 2 * n + 5)
      assert.equal(e.wide(n + 0.5), 2 * n + 1.25)
    }
    assert.equal(e.held(20000), 20000)
    assert.equal(e.repeat(10000), 30000)
    assert.throws(() => e.conflict(1), WebAssembly.RuntimeError)
    assert.throws(() => e.writer(1), WebAssembly.RuntimeError)
    assert.equal(e.repeat(10000), 30000)
  })
}

function ownedFixture(name, positive) {
  const group = positive ? 'positive' : 'negative'
  const path = new URL('../ownership/' + group + '/' + name + '.te', valueFixtures)
  const text = readFileSync(path, 'utf8')
  return '@wasm(backend:"direct")\n' +
    text.replace('fn main()', positive ? 'fn verify()' : 'export native fn probe()')
}

if (backends.includes('direct')) {
  test('direct projects a nullable Owned payload only after flow narrowing', t => {
    const source = ownedFixture('owned-narrowed', true) +
      '\nexport native fn testValue(n: int): int => projected(n);'
    const e = localCalls(t, 'direct', source)
    for (let n = -128; n <= 128; ++n) {
      assert.equal(e.testValue(n), n === 0 ? -1 : 4 * n + 5)
    }
    const bad = project(t)
    for (const name of ['owned-unchecked-field', 'owned-unchecked-method']) {
      writeFileSync(bad.source, ownedFixture(name, false))
      const result = bad.command('direct', ['check', ...args])
      assert.equal(result.status, 1, name)
      assert.match(result.stderr, /not present in every union alternative/)
    }
  })
}

if (backends.includes('direct')) {
  test('direct reborrows an exclusive Owned payload while rejecting aliasing and moved owners', t => {
    const source = ownedFixture('owned-ref-mut', true) +
      '\nexport native fn testValue(n: int): int => mutate(n);'
    const e = localCalls(t, 'direct', source)
    for (let n = -128; n <= 128; ++n) assert.equal(e.testValue(n), 2 * n + 13)
    const bad = project(t)
    for (const [name, message] of [
      ['owned-ref-mut-readonly', /borrowed for reading/],
      ['owned-ref-mut-live', /conflicting reference remains in use/],
      ['owned-ref-mut-alias', /exclusive reference remains in use/],
      ['owned-ref-mut-after-move', /moved and is no longer available/],
    ]) {
      writeFileSync(bad.source, ownedFixture(name, false))
      const result = bad.command('direct', ['check', ...args])
      assert.equal(result.status, 1, name)
      assert.match(result.stderr, message)
    }
  })
}

for (const backend of backends) {
  test(backend + ' round-trips JSON numbers through owned records and UTF-16 text without a host', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/direct_json.te', import.meta.url), 'utf8')
    const e = localCalls(t, backend, source)
    const bytes = new Uint8Array(e.data.buffer)
    function input(text) {
      bytes.set(Buffer.from(text, 'ascii'))
      return text.length
    }
    function output(length) {
      assert.ok(length > 0 && length <= 25)
      return Buffer.from(bytes.subarray(0, length)).toString('ascii')
    }
    const decode = text => e.decode(input(text), NaN)
    for (const [value, spelling] of [
      [0, '0'], [-0, '-0'], [0.1, '0.10000000000000001'], [1e-4, '0.0001'],
      [1e-5, '1.0000000000000001e-05'], [1e16, '10000000000000000'], [1e17, '1e+17'],
      [123456789012345.125, '123456789012345.12'], [123456789012345.875, '123456789012345.88'],
      [Number.MIN_VALUE, '4.9406564584124654e-324'], [2 ** -1022, '2.2250738585072014e-308'],
      [-Number.MAX_VALUE, '-1.7976931348623157e+308']
    ]) {
      assert.equal(output(e.encode(value)), spelling)
      assert.equal(decode(spelling), value)
    }
    for (const value of [Infinity, -Infinity, NaN]) assert.equal(e.encode(value), -1)
    for (const text of ['01', '.5', '1.', '1e+', 'NaN', 'null', '1\0', '1e99999999999', '1.7976931348623159e308']) {
      assert.ok(Number.isNaN(decode(text)), text)
    }
    assert.equal(decode('-1e-99999999999'), -0)
    assert.equal(decode('-0e99999999999'), -0)
    assert.equal(decode('0.' + '0'.repeat(1100) + '125e1100'), 0.125)
    // Put the deciding digit beyond the entire stored significand. Exercise
    // the first subnormal, the normal transition, ties of opposite parity
    // around one, and the midpoint where rounding overflows binary64.
    for (const [odd, power] of [[1n, -1075], [2n ** 53n - 1n, -1075],
      [2n ** 53n + 1n, -53], [2n ** 53n + 3n, -53], [2n ** 54n - 1n, 970]]) {
      const digits = power < 0 ? odd * 5n ** BigInt(-power) : odd << BigInt(power)
      for (const delta of [-1n, 0n, 1n]) {
        const text = String(digits * 10n ** 900n + delta) + 'e-' + (900 + Math.max(0, -power))
        for (const signed of [text, '-' + text]) {
          const want = Number(signed)
          assert.equal(decode(signed), Number.isFinite(want) ? want : NaN)
        }
      }
    }
    for (let exponent = -1074; exponent <= 1023; exponent += 7) {
      const value = 1.2345678901234567 * 2 ** exponent
      assert.equal(decode(output(e.encode(value))), value)
    }
    const fields = '"name":"\\u03b2","values":[1.25e-1]'
    for (const id of [9007199254740993n, -(1n << 63n), (1n << 63n) - 1n]) {
      assert.equal(e.record(input('{"id":' + id + ',' + fields + '}'), 0n), id)
    }
    for (const bad of ['"id":1,"id":2', '"id":4,"extra":true', '"id":9223372036854775808']) {
      assert.equal(e.record(input('{' + bad + ',' + fields + '}'), 0n), 0n)
    }
  })
}

if (backends.includes('direct')) {
  for (const features of ['none', 'bulk-memory']) {
    test('direct searches and copies exact UTF-16 ranges on ' + features, t => {
      const { e, bytes, read } = canonical(t, features, 'direct_text_ranges.te')
      const pack = units => bytes(new Uint16Array(units), 2)
      function check(input, pattern, pos) {
        const text = String.fromCharCode(...input)
        const needle = String.fromCharCode(...pattern)
        const result = e.inspect(...pack(input), ...pack(pattern), pos,
          text.indexOf(needle, pos), text.lastIndexOf(needle, pos),
          +text.startsWith(needle, pos), +text.endsWith(needle, pos), text === needle ? 0 : text < needle ? -1 : 1)
        assert.equal(result, 1, JSON.stringify([input, pattern, pos]))
      }
      const alphabet = [0, 1, 0x7fff, 0x8000, 0xd800, 0xdc00, 0xffff, 0, 0xd83d, 0xde00, 0x7f]
      for (let n = 0; n <= alphabet.length; ++n) {
        const input = alphabet.slice(0, n)
        for (let first = 0; first <= n; ++first) {
          for (let end = first; end <= n; ++end) {
            const pattern = input.slice(first, end)
            for (const pos of [-2147483648, first - 1, first, first + 1, end, n, 2147483647]) {
              check(input, pattern, pos)
            }
            const out = e.replay(...pack(input), first, end)
            const received = new Uint16Array(e.memory.buffer, read(out), read(out + 4))
            assert.deepEqual([...received], [65, ...pattern, 65, ...pattern])
            e.cabi_post_replay(out)
          }
        }
      }
      for (const [start, end] of [[-1, 0], [-3, -1], [4, 3], [0, 12], [12, 12]]) {
        assert.throws(() => e.replay(...pack(alphabet), start, end), WebAssembly.RuntimeError)
      }
      for (const offset of [0, 1, 3, 4, 15, 16, 31, 32, 257, 510]) {
        const input = Array(513).fill(65)
        input[offset] = 66
        const pattern = Array(65).fill(65)
        pattern[60] = 66
        for (const pos of [-1, 0, 1, offset, 513]) check(input, pattern, pos)
      }
      // Long matching prefixes repeatedly fail just before the tail.
      // The late match is reached through the checked two-way fallback.
      for (const size of [63, 128, 129, 513]) {
        const input = Array(2048).fill(65)
        const pattern = Array(size).fill(65)
        pattern[size - 2] = 66
        check(input, pattern, 0)
        input[input.length - 2] = 66
        check(input, pattern, 1)
      }
    })

    test('direct counts UTF-16 range copies only for actual writes on ' + features, t => {
      const e = localCalls(t, 'direct', `@wasm(backend: "direct")
        import { TextBuilder } from "std/text";
        import { beginNoArrayClones, endNoArrayClones, beginNoAllocations,
            endNoAllocations, liveAllocationCount } from "std/testing";

        fn repeated(n: int): string {
            let result = "a";
            for (let i = 0; i < n; i += 1) { result = result + result; }
            return result;
        }

        export native fn check(n: int): int {
            const text = repeated(n);
            const pattern = repeated(5) + "ba";
            let b = TextBuilder.make();
            b.reserve(text.length);
            beginNoAllocations();
            b.appendRange(text, 1, text.length - 2);
            const first = text.indexOf(pattern);
            const last = text.lastIndexOf(pattern);
            const prefix = text.startsWith(pattern);
            const suffix = text.endsWith(pattern);
            const prior = b.build();
            b.appendRange(prior, 0, 0);
            endNoAllocations();
            if first != -1 || last != -1 || prefix || suffix || prior.length != text.length - 3 {
                return -1;
            }
            return b.length();
        }

        export native fn changedBuilder(): int {
            let b = TextBuilder.make();
            b.reserve(64);
            b.append("abcdef");
            const prior = b.build();
            beginNoArrayClones();
            b.appendRange(prior, 0, 2);
            endNoArrayClones();
            return b.length() + prior.length;
        }

        export native fn longMiss(): int {
            const text = repeated(12);
            beginNoAllocations();
            const first = text.indexOf("zzzzzz", 0);
            const last = text.lastIndexOf("zzzzzz", text.length);
            endNoAllocations();
            return first + last;
        }

        export native fn live(): u64 => liveAllocationCount();
      `, ['--memory-check', '--wasm-features', features])
      for (let i = 6; i <= 10; ++i) {
        assert.equal(e.check(i), (1 << i) - 3)
        assert.equal(e.live(), 0n)
      }
      assert.equal(e.longMiss(), -2)
      assert.equal(e.live(), 0n)
      assert.throws(() => e.changedBuilder(), WebAssembly.RuntimeError)
    })
  }

  for (const [relative, call, replacement] of [
    ['text/index.te', 'match codeUnit(text,index){Ok(value)=>{return value;},Err(error)=>{panic(error);}}', 'return 23;'],
    ['internal/text_access.te', '=>textCodeUnitPrimitive(text,index);', '=>Ok(23);'],
    ['collections/index.te', 'arrayReserve(self, capacity);',
      'if capacity == 4 || capacity == 256 { panic("custom reservation"); } arrayReserve(self, capacity);']
  ]) {
    test('direct honors an SDK text range override in ' + relative, t => {
      const { source, path, command } = project(t)
      writeFileSync(source, `@wasm(backend: "direct")
        import { TextBuilder } from "std/text";
        export native fn search(): int {
            const text = "abcde";
            const needle = "zz";
            if text.indexOf(needle, 1) != 1 { return -1; }
            if text.lastIndexOf(needle, 2) != 2 { return -2; }
            if !text.startsWith(needle, 2) { return -3; }
            if !text.endsWith(needle, 4) { return -4; }
            return 1;
        }
        export native fn longSearch(): int {
            let text = "a";
            for (let i = 0; i < 12; i += 1) { text = text + text; }
            return text.indexOf("zzzzzz", 0);
        }
        export native fn copy(): int {
            let out = TextBuilder.make();
            out.appendRange("abcdef", 1, 5);
            return out.finish() == "bcde" ? 1 : 0;
        }
      `)
      const root = join(dirname(source), 'std')
      cpSync(fileURLToPath(new URL('../../std/', import.meta.url)), root, {
        recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p))
      })
      const target = join(root, relative)
      const original = readFileSync(target, 'utf8')
      assert.equal(original.split(call).length, 2)
      writeFileSync(target, original.replace(call, replacement))
      const result = command('direct', ['build', ...args, '--prod', '-o', 'out.wasm'], {
        TEYRA_STD_SOURCE_DIR: root, TEYRA_STD_BUNDLE: undefined, TEYRA_STD_MANIFEST: undefined
      })
      assert.equal(result.status, 0, result.error?.message ?? result.stderr)
      const module = new WebAssembly.Module(readFileSync(path))
      const e = new WebAssembly.Instance(module).exports
      if (relative === 'collections/index.te') {
        assert.equal(e.search(), -1)
        assert.throws(() => e.copy(), WebAssembly.RuntimeError)
        const fresh = new WebAssembly.Instance(module).exports
        assert.throws(() => fresh.longSearch(), WebAssembly.RuntimeError)
      } else {
        assert.equal(e.search(), 1)
        assert.equal(e.longSearch(), 0)
        assert.equal(e.copy(), 0)
      }
    })
  }
}

if (backends.includes('direct')) {
  test('direct preserves managed slots through recursive host callbacks', t => {
    const code = `@wasm(backend: "direct")
      import native fn bounce(n: i32): i32 from "wasm/test" as "bounce";
      import { allocationCount, liveAllocationCount } from "std/testing";

      type Pair = { x: int, y: int };
      fn hold(n: int): Result<Pair, string> => Ok({ x: n, y: n + 1 });

      export native fn entered(depth: int): int {
          const token = hold(depth);
          const inner = unsafe bounce(depth);
          return match token {
              Ok(pair) => pair.x == depth && pair.y == depth + 1 ? inner + pair.x : -2000000,
              Err(_) => -3000000
          };
      }

      export native fn total(): u64 => allocationCount();
      export native fn live(): u64 => liveAllocationCount();
    `
    const e = localCalls(t, 'direct', code, ['--memory-check', '--wasm-features', 'none'], {
      test: { bounce: n => n === 0 ? 123 : e.entered(n - 1) }
    })
    for (const depth of [0, 20, 70, 1, 20]) {
      assert.equal(e.entered(depth), 123 + depth * (depth + 1) / 2)
      assert.equal(e.live(), 0n)
    }
    assert.ok(e.total() > 0n)
  })
}
