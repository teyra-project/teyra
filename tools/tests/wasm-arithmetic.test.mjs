import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']
const operations = [
  ['Add', '+', (a, b) => a + b],
  ['Sub', '-', (a, b) => a - b],
  ['Mul', '*', (a, b) => a * b],
  ['Div', '/', (a, b) => a / b],
  ['Rem', '%', (a, b) => a % b]
]
const types = ['i64', 'u64']
const source = types.flatMap(type => operations.map(([op, symbol]) =>
  `export native fn ${type}${op}(a: ${type}, b: ${type}): ${type} => a ${symbol} b;`
)).join('\n')

// Include the exact signed square-root boundary, carries across 32-bit
// limbs, and the asymmetric signed minimum. Pass u64 values as i64 bits.
const half = 1n << 63n
const full = 1n << 64n
const boundaries = [
  0n, 1n, 2n, 3n, 3037000499n, 3037000500n,
  (1n << 32n) - 1n, 1n << 32n, (1n << 32n) + 1n,
  half - 1n, half, half + 1n, full - 2n, full - 1n
]

function verify(exports, type) {
  const min = type === 'i64' ? -half : 0n
  const max = type === 'i64' ? half - 1n : full - 1n
  const decode = x => type === 'i64' ? BigInt.asIntN(64, x) : BigInt.asUintN(64, x)
  const values = [...new Set(boundaries.flatMap(n => [decode(n), decode(-n)]))]
  for (const a of values) for (const b of values) {
    for (const [op, , compute] of operations) {
      const name = type + op
      const label = `${name}(${a}, ${b})`
      const invoke = () => exports[name](BigInt.asIntN(64, a), BigInt.asIntN(64, b))
      // Teyra also traps on MIN % -1, although Wasm rem_s returns zero.
      const invalid = (op === 'Div' || op === 'Rem') && (b === 0n || (a === -half && b === -1n))
      const expected = invalid ? null : compute(a, b)
      if (expected === null || expected < min || expected > max) {
        assert.throws(invoke, WebAssembly.RuntimeError, label)
      } else {
        assert.equal(decode(invoke()), expected, label)
      }
    }
  }
}

for (const backend of backends) {
  // Different optimization passes can reintroduce a compiler-rt libcall
  // in an otherwise standalone module. Test the linked binary at each level.
  const levels = backend === 'llvm' ? ['0', '1', '2', '3', 's', 'z'] : [null]
  for (const level of levels) {
    const flags = level === null ? [] : ['--wasm-opt', level]
    test([backend, ...flags].join(' ') + ' links standalone checked 64-bit arithmetic', t => {
      const cwd = mkdtempSync(join(tmpdir(), 'teyra-wasm-arithmetic-'))
      t.after(() => rmSync(cwd, { recursive: true, force: true }))
      writeFileSync(join(cwd, 'main.te'), source)
      const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
      if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'clang-is-absent')
      const result = spawnSync(compiler, [
        'build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
        '--wasm-backend', backend, ...flags, '-o', 'math.wasm'
      ], { cwd, env, encoding: 'utf8', timeout: 90000 })
      assert.equal(result.status, 0, result.error?.message ?? result.stderr)
      const output = join(cwd, 'math.wasm')
      if (env.WASM_TOOLS) execFileSync(env.WASM_TOOLS, ['validate', output])
      const module = new WebAssembly.Module(readFileSync(output))
      assert.deepEqual(WebAssembly.Module.imports(module), [])
      const { exports } = new WebAssembly.Instance(module)
      for (const type of types) verify(exports, type)
    })
  }
}

if (backends.includes('llvm')) {
  for (const level of ['0', '3']) {
    test('llvm wasm32 formats narrow integers and mixed template parts at -O' + level, t => {
      const cwd = mkdtempSync(join(tmpdir(), 'teyra-format-'))
      t.after(() => rmSync(cwd, { recursive: true, force: true }))
      const body = `
import { toString } from "std/text";

export native fn narrow(num: i32, small: int): i32 {
    const text = \`А🙂\${i8(num)}|\${i16(num)}|\${small}|\${small < 0}\`;
    return text == "А🙂-128|-128|-2147483648|true" ? 1 : 0;
}

export native fn unsignedText(byte: i32, short: i32, word: u32): i32 {
    const text = toString(u8(byte)) + "/" + toString(u16(short)) + "/" + toString(word);
    return text == "255/65535/4294967295" ? 1 : 0;
}
`
      writeFileSync(join(cwd, 'main.te'), body)
      const result = spawnSync(compiler, [
        'build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
        '--wasm-backend', 'llvm', '--wasm-opt', level, '-o', 'format.wasm'
      ], { cwd, env: { ...process.env, TEYRA_BUILD_WORKER: '0' }, encoding: 'utf8', timeout: 90000 })
      assert.equal(result.status, 0, result.error?.message ?? result.stderr)
      const module = new WebAssembly.Module(readFileSync(join(cwd, 'format.wasm')))
      assert.deepEqual(WebAssembly.Module.imports(module), [])
      const { exports } = new WebAssembly.Instance(module)
      assert.equal(exports.narrow(-128, -2147483648), 1)
      assert.equal(exports.narrow(0, 0), 0)
      assert.equal(exports.unsignedText(255, 65535, 4294967295), 1)
      assert.equal(exports.unsignedText(255, 65535, 0), 0)
    })
  }
}

for (const backend of backends) {
  for (const level of backend === 'llvm' ? ['0', '3'] : ['0']) {
    test(backend + ' compares unmodified UTF-16 units before prefix length, -O' + level, t => {
      const cwd = mkdtempSync(join(tmpdir(), 'teyra-order-'))
      t.after(() => rmSync(cwd, { recursive: true, force: true }))
      const values = ['', '\0', 'a', 'aa', 'a\0', 'a\0b', '\u00ff', '\u0100', '\u7fff', '\u8000',
        '\ud800', '😀', '\udc00', '\ue000', '\uffff', 'abc', 'a']
      const literals = values.map(value => JSON.stringify(value))
      const body = `
export native fn order(i: i32, j: i32): i32 {
    const values = [${literals.join(', ')}];
    const x = values[int(i)];
    const y = values[int(j)];
    if x < y && x <= y { return -1; }
    if x > y && x >= y { return 1; }
    if x == y && x <= y && x >= y { return 0; }
    return 42;
}
`
      writeFileSync(join(cwd, 'main.te'), body)
      const flags = backend === 'llvm' ? ['--wasm-opt', level] : []
      const result = spawnSync(compiler, [
        'build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
        '--wasm-backend', backend, ...flags, '-o', 'order.wasm'
      ], { cwd, env: { ...process.env, TEYRA_BUILD_WORKER: '0' }, encoding: 'utf8', timeout: 90000 })
      assert.equal(result.status, 0, result.error?.message ?? result.stderr)
      const module = new WebAssembly.Module(readFileSync(join(cwd, 'order.wasm')))
      assert.deepEqual(WebAssembly.Module.imports(module), [])
      const { order } = new WebAssembly.Instance(module).exports
      values.forEach((x, i) => values.forEach((y, j) => {
        assert.equal(order(i, j), x < y ? -1 : x > y ? 1 : 0, i + ' vs ' + j)
      }))
    })
  }
}
