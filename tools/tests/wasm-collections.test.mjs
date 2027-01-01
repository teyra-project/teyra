import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { randomBytes } from 'node:crypto'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']
const random = 'wasi:random/random@0.2.0'

function build(t, backend, source, bad = false) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-collections-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  writeFileSync(join(cwd, 'main.te'), source)
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'no-clang')
  const result = spawnSync(compiler, [
    'build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
    '--wasm-backend', backend, '-o', 'maps.wasm'
  ], { cwd, env, encoding: 'utf8', timeout: 90000 })
  if (bad) {
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /WebAssembly (host|interface) import/)
    return
  }
  assert.equal(result.status, 0, result.error?.message ?? result.stderr)
  const file = join(cwd, 'maps.wasm')
  if (process.env.WASM_TOOLS) execFileSync(process.env.WASM_TOOLS, ['validate', file])
  return new WebAssembly.Module(readFileSync(file))
}

const source = (host) => `
import { Map, Set } from "std/maps";
import { HashSeed } from "std/hash";
import { clone } from "std/memory";

export native fn lookup(x: int): int {
    ${host ? '' : 'const key = new HashSeed { k0: u64(0x01020304), k1: u64(0x0708090a) };'}
    let ids = Map<int, string>.${host ? 'make()' : 'makeSeeded(clone(key))'};
    ids.set(x, "ok");
    ids.set(-1, "e");
    const size = (ids.get(x) ?? "").length;

    let names = Map<string, int>.${host ? 'make()' : 'makeSeeded(clone(key))'};
    names.set("hi", -100);
    names.set("😀", size);
    names.set("Hi", -200);
    const value = names.get("😀") ?? -1;
    let seen = Set<int>.${host ? 'make()' : 'makeSeeded(clone(key))'};
    seen.add(x);
    seen.add(x);
    return seen.size() == 1 && seen.has(x) ? value : -2;
}
`

for (const backend of backends) {
  test(backend + ' reads aggregate map entries and array elements without losing ownership', t => {
    const mod = build(t, backend, `
import { Map } from "std/maps";
import { clone } from "std/memory";

struct Row { id: int; payload: int[]; }
fn project(item: &Row): int => item.id + item.payload[0];
fn matches(item: &Row): bool => item.payload[0] == 3;
fn total(sum: int, item: &Row): int => sum + project(item);

export native fn probe(x: int): int {
    const values = [
        new Row { id: x, payload: [2] }, new Row { id: x + 1, payload: [3] }
    ];
    const keys = values.map(project);
    const inferred = values.map(item => item.id);
    let chosen = values.filter(matches);
    chosen[0].payload[0] = 42;
    if values[1].payload[0] != 3 || inferred[1] != x + 1 { return -1; }
    let index = Map<int, Row>.makeBy(k => u64(1), (a, b) => a == b);
    index.set(1, clone(values[0]));
    index.set(2, clone(values[1]));
    const a = index.read(1, project) ?? 0;
    const b = index.read(2, item => item.payload[0]) ?? 0;
    if index.read(3, project) != null || a != keys[0] || b != 3 { return -2; }
    return values.reduce(total, 0) + a + b;
}`)
    assert.deepEqual(WebAssembly.Module.imports(mod), [])
    const { probe } = new WebAssembly.Instance(mod).exports
    for (let i = 0; i < 2000; i++) assert.equal(probe(i), 3 * i + 11)
  })

  for (const host of [false, true]) {
    test(backend + (host ? ' obtains map and set seeds from the WASI random interface'
                         : ' links explicitly seeded maps and sets with zero host imports'), t => {
      const mod = build(t, backend, source(host))
      const functions = [{ module: random, name: 'get-random-u64', kind: 'function' }]
      assert.deepEqual(WebAssembly.Module.imports(mod), host ? functions : [])
      let draws = 0
      const imports = host ? {
        [random]: { 'get-random-u64'() { draws++; return randomBytes(8).readBigUInt64LE() } }
      } : {}
      if (host) assert.throws(() => new WebAssembly.Instance(mod))
      const { lookup } = new WebAssembly.Instance(mod, imports).exports
      const samples = [-2147483648, -3, -1, 0, 1, 7, 2147483647]
      for (let i = 0; i < 128; ++i) {
        const n = samples[i % samples.length]
        assert.equal(lookup(n), n === -1 ? 1 : 2)
      }
      assert.equal(draws, host ? 128 * 3 * 2 : 0)
    })
  }

  test(backend + ' rejects malformed versioned interface import paths and fields', t => {
    for (const [ns, field] of [
      ['wasi:random/../random@0.2.0', 'next'], ['wasi:random/random@0.02.0', 'next'],
      ['wasi:random/random@0.2', 'next'], ['wasi:random/random@0.2.0', 'get--word'],
      ['host', 'get-word']
    ]) {
      build(t, backend, `
import native fn get(): u64 from "wasm/${ns}" as "${field}";
export native fn call(): u64 => unsafe get();
`, true)
    }
  })
}
