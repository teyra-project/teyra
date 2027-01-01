import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']
const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_reactivity.te', import.meta.url)
const effect = new URL('../../compiler/tests/fixtures/wasm/guest_effect.te', import.meta.url)
const outlet = new URL('../../compiler/tests/fixtures/wasm/guest_route_outlet.te', import.meta.url)
const textInput = new URL('../../compiler/tests/fixtures/wasm/guest_text_input.te', import.meta.url)
const random = 'wasi:random/random@0.2.0'
const clock = 'wasi:clocks/monotonic-clock@0.2.0'

function build(t, backend, source, { reject, mvp, checks } = {}) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-reactivity-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  writeFileSync(join(cwd, 'main.te'), source)
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'no-clang')
  const args = backend === 'native' ? ['run', 'main.te', '--memory-check'] :
    ['build', 'main.te', '--lib', '--prod', '--target', 'wasm32-unknown-unknown',
      '--wasm-backend', backend, '-o', 'guest.wasm']
  if (mvp) args.push('--wasm-features', 'none')
  if (checks) args.push('--memory-check')
  const result = spawnSync(cli, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
  if (reject) {
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, reject)
    return
  }
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (backend === 'native') return
  const file = join(cwd, 'guest.wasm')
  if (process.env.WASM_TOOLS) {
    const args = mvp ? ['validate', '--features=mvp', file] : ['validate', file]
    execFileSync(process.env.WASM_TOOLS, args)
  }
  return new WebAssembly.Module(readFileSync(file))
}

function repeat(memory, count, check) {
  check()
  const bytes = memory.buffer.byteLength
  for (let i = 0; i < count; ++i) check()
  assert.equal(memory.buffer.byteLength, bytes)
}

if (backends.includes('llvm')) {
  test('llvm reaches the reactive depth diagnostic before exhausting the default guest stack', t => {
    const mod = build(t, 'llvm', `import { createScope, scoped, store, computedResult } from "std/reactivity";

export native fn probe(depth: int): int {
    const scope = createScope();
    const root = store(0);
    let current = root.readonly();
    for (let i = 0; i < depth; i += 1) {
        const previous = current;
        current = computedResult<int>(() => {
            const value = previous.tryGet()?;
            return Ok(value + 1);
        });
    }
    const result = scoped(scope, () => {
        const status = match current.tryGet() {
            Ok(value) => value,
            Err(message) => message == "computed dependency depth exceeds 128" ? -128 : -1
        };
        if root.get() != 0 { return -2; }
        return status;
    });
    match scope.dispose() { Ok(_) => {}, Err(_) => { return -3; } }
    return result;
}`, { mvp: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    for (let i = 0; i < 3; ++i) {
      assert.equal(probe(32), 32)
      assert.equal(probe(200), -128)
    }
  })

  test('native effects and temporary event subscriptions release their allocations', t => {
    build(t, 'native', readFileSync(effect, 'utf8') + `
fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe(0) != 42 || probe(1) != 1 || probe(2) != 2 { panic("effect"); }
        if listeners() != 25 { panic("temporary subscription"); }
        if !retired(0) || !retired(1) || !retired(2) { panic("effect lifetime"); }
    }
}`)
  })
}

for (const backend of backends) {
  test(backend + ' scopes guest text input across edits, denial, suspension and cancellation', t => {
    const mod = build(t, backend, readFileSync(textInput), { mvp: true, checks: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe, live, close } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    assert.equal(probe(0), 0)
    const idle = live()
    const cases = ['unavailable', 'clipboard', 'password', 'reentrant edit', 'resume', 'cancel']
    for (let i = 0; i < 8; ++i) {
      for (const [mode, label] of cases.entries()) {
        assert.equal(probe(mode), mode, label)
        assert.equal(live(), idle, label)
      }
      assert.equal(probe(7), 7, 'borrowed handlers and text')
      assert.equal(live(), idle)
    }
    assert.equal(probe(6), 6)
    assert.ok(live() > idle)
    assert.equal(close(), 0n)
  })

  test(backend + ' mounts the nearest outlet without copying hidden pages and releases suspended views', t => {
    const mod = build(t, backend, readFileSync(outlet), { mvp: true, checks: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe, live, close } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    const narrow = probe(0)
    assert.ok(narrow >= 0)
    const idle = live()
    for (let i = 0; i < 8; ++i) {
      assert.equal(probe(1), narrow)
      assert.equal(live(), idle)
      assert.equal(probe(2), 2)
      assert.equal(live(), idle)
      assert.equal(probe(3), 3)
      assert.equal(live(), idle)
      assert.equal(probe(0), narrow)
      assert.equal(live(), idle)
    }
    assert.equal(probe(4), 4)
    assert.ok(live() > idle)
    assert.equal(close(), 0n)
  })

  test(backend + ' settles effects and prunes mapped events after the last listener on MVP', t => {
    const mod = build(t, backend, readFileSync(effect), { mvp: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe, listeners, retired, memory } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    repeat(memory, 1000, () => {
      assert.equal(probe(0), 42)
      assert.equal(probe(1), 1)
      assert.equal(probe(2), 2)
      assert.equal(listeners(), 25)
      for (const mode of [0, 1, 2]) assert.equal(retired(mode), 1, 'retire mode ' + mode)
    })
  })

  test(backend + ' updates and disposes an isolated reactive model on each guest call', t => {
    const mod = build(t, backend, readFileSync(fixture))
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    assert.throws(() => new WebAssembly.Instance(mod))
    let draws = 0n
    const { probe, memory } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => ++draws }
    }).exports
    repeat(memory, 1000, () => assert.equal(probe(), 13))
    assert.ok(draws > 0n)
  })

  test(backend + ' prunes dead models in the default scope across guest calls', t => {
    const mod = build(t, backend, `import { store } from "std/reactivity";
struct Model { count: int; name: string; }
export native fn probe(): int {
    const item = store(new Model { count: 9, name: "left" });
    item.value.count += 4;
    item.value.name = "ready";
    return item.value.name == "ready" ? item.value.count : -1;
}`)
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe, memory } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    // The default scope prunes dead keys in batches of 64. Fill and reuse
    // its table before checking that further batches stay within the heap.
    for (let i = 0; i < 512; ++i) assert.equal(probe(), 13)
    repeat(memory, 2048, () => assert.equal(probe(), 13))
  })

  test(backend + ' reads std/time monotonic nanoseconds from the host on MVP', t => {
    const mod = build(t, backend, `import { monotonicNanos } from "std/time";
export native fn sample(): u64 => monotonicNanos();`, { mvp: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: clock, name: 'now', kind: 'function' }
    ])
    let now = 0n
    const { sample } = new WebAssembly.Instance(mod, { [clock]: { now: () => now } }).exports
    for (now of [0n, 2n ** 53n + 1n, 2n ** 63n + 5n, 2n ** 64n - 1n]) {
      assert.equal(BigInt.asUintN(64, sample()), now)
    }
  })

  test(backend + ' uses a single monotonic clock for std/time and the reactive inspector', t => {
    const mod = build(t, backend, `import { monotonicNanos } from "std/time";
import { createScope, inspectReactivity, scoped, store } from "std/reactivity";
export native fn measure(): u64 {
    const scope = createScope();
    const start = monotonicNanos();
    const inspector = scoped(scope, () => inspectReactivity(8));
    scoped(scope, () => {
        const count = store(1);
        count.value += 1;
    });
    const records = inspector.records();
    inspector.stop();
    match scope.dispose() { Ok(_) => {}, Err(_) => { return 0; } }
    if records.length != 1 || records[0].timeNanos != 7 { return 0; }
    return monotonicNanos() - start;
}`, { mvp: true })
    const imports = WebAssembly.Module.imports(mod).sort((a, b) => a.module.localeCompare(b.module))
    assert.deepEqual(imports, [
      { module: clock, name: 'now', kind: 'function' },
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    let now = 2n ** 53n
    const { measure } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n },
      [clock]: { now: () => (now += 7n) }
    }).exports
    assert.equal(measure(), 21n)
    assert.equal(now, 2n ** 53n + 28n)
  })

  test(backend + ' imports a monotonic clock only for an active reactive inspector', t => {
    const mod = build(t, backend, `import { createScope, inspectReactivity, scoped, store } from "std/reactivity";

export native fn probe(): int {
    const scope = createScope();
    const inspector = scoped(scope, () => inspectReactivity(8));
    scoped(scope, () => {
        const count = store(9);
        count.value += 4;
        count.value += 2;
    });
    const records = inspector.records();
    inspector.stop();
    match scope.dispose() { Ok(_) => {}, Err(_) => { return -1; } }
    if inspector.active() || records.length != 2 { return -2; }
    if records[0].timeNanos != 7 || records[1].timeNanos != 14 { return -3; }
    return 1;
}`)
    const imports = WebAssembly.Module.imports(mod).sort((a, b) => a.module.localeCompare(b.module))
    assert.deepEqual(imports, [
      { module: clock, name: 'now', kind: 'function' },
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    assert.throws(() => new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }))
    let now = 0n
    const { probe, memory } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n },
      [clock]: { now: () => (now += 7n) }
    }).exports
    repeat(memory, 128, () => assert.equal(probe(), 1))
    assert.equal(now, 129n * 3n * 7n)
  })

  test(backend + ' drops nested erased values and handles early errors without host imports', t => {
    const mod = build(t, backend, `import { clone, replace } from "std/memory";

interface Label {
    name: string;
    consume(self: &move Self): int;
}
struct Branch {
    name: string;
    children: (dyn Label)[];
}
fn Branch.consume(self: &move Self): int => self.name.length + self.children.length;

fn snapshot(value: &dyn Label): dyn Label => clone(value);
fn tail(fail: bool): Result<string, string> {
    if fail { return Err("cancel"); }
    return Ok("tail");
}
fn early(value: dyn Label, fail: bool): Result<int, string> {
    const suffix = tail(fail)?;
    return Ok(value.consume() + suffix.length);
}

export native fn walk(depth: int): int {
    let tree: (dyn Label)[] = [];
    for (let i = 0; i < depth; i += 1) {
        const node: dyn Label = new Branch { name: "🪐", children: replace(tree, []) };
        tree.pushMove(node);
    }
    let copy = clone(tree);
    tree.clear();
    if copy.length == 0 { return 0; }
    copy[0].name = "test";
    match early(snapshot(copy[0]), true) {
        Ok(_) => { return -1; },
        Err(reason) => { if reason != "cancel" { return -2; } }
    }
    return match early(snapshot(copy[0]), false) { Ok(value) => value, Err(_) => -3 };
}

export native fn probe(): int {
    const leaf = new Branch { name: "🪐", children: [] };
    const boxed = snapshot(leaf);
    return boxed.consume();
}`)
    assert.deepEqual(WebAssembly.Module.imports(mod), [])
    const { probe, walk, memory } = new WebAssembly.Instance(mod).exports
    repeat(memory, 8, () => {
      assert.equal(probe(), 2)
      assert.equal(walk(0), 0)
      assert.equal(walk(1), 8)
      assert.equal(walk(2048), 9)
    })
  })

  test(backend + ' releases a deep owner tree and runs each cleanup once', t => {
    const mod = build(t, backend, `import { owner } from "std/reactivity";
import { clone, read, share, write } from "std/memory";

export native fn probe(): int {
    const root = owner();
    let leaf = clone(root);
    const count = share(0);
    for (let i = 0; i < 1024; i += 1) {
        leaf = leaf.child();
        const _ = leaf.onCleanup(() => { write(count, value => { value += 1; }); });
    }
    match root.dispose() { Ok(_) => {}, Err(_) => { return -1; } }
    if !leaf.disposed() { return -2; }
    return read(count, value => value);
}`)
    assert.deepEqual(WebAssembly.Module.imports(mod), [])
    const { probe, memory } = new WebAssembly.Instance(mod).exports
    repeat(memory, 4, () => assert.equal(probe(), 1024))
  })

  test(backend + ' hashes live and expired weak keys by identity without reading the payload', t => {
    const mod = build(t, backend, `import { clone, downgrade, share, upgrade } from "std/memory";
import { HashSeed, hash } from "std/hash";
import { Map } from "std/maps";

fn stale(): Weak<int> {
    const cell = share(17);
    return downgrade(cell);
}

export native fn probe(): int {
    const seed = new HashSeed { k0: 31, k1: 71 };
    const a = share(17);
    const b = share(17);
    const weak = downgrade(a);
    if hash(a, seed) != hash(weak, seed) { return -1; }
    const expired = stale();
    if upgrade(expired) != null { return -2; }
    let table = Map<Weak<int>, int>.makeSeeded(clone(seed));
    table.set(clone(weak), 3);
    table.set(downgrade(b), 4);
    table.set(clone(expired), 6);
    return (table.get(weak) ?? 0) + (table.get(downgrade(b)) ?? 0) + (table.get(expired) ?? 0);
}`)
    assert.deepEqual(WebAssembly.Module.imports(mod), [])
    const { probe, memory } = new WebAssembly.Instance(mod).exports
    repeat(memory, 128, () => assert.equal(probe(), 13))
  })

  test(backend + ' rejects returning a borrowed interface as owned storage', t => {
    build(t, backend, `interface Label { name: string; }
struct Model { name: string; }
fn alias(value: &dyn Label): dyn Label => value;
export native fn probe(): int {
    const item = new Model { name: "owned" };
    const illegal = alias(item);
    return illegal.name.length;
}`, { reject: /cannot move 'value' because this parameter is borrowed/ })
  })
}

if (backends.includes('llvm')) {
  test('llvm rejects a strong reference cycle behind an erased interface', t => {
    build(t, 'llvm', `interface Label { name: string; }
struct Link { target: Shared<Cycle>; }
struct Cycle {
    name: string;
    links: Link[];
}
export native fn probe(): int {
    const item: dyn Label = new Cycle { name: "test", links: [] };
    return item.name.length;
}`, { reject: /unsupported owned storage in (?:Cycle|Link)\. .*Shared.*Weak.*Owned/ })
  })
}

if (backends.includes('direct')) {
  test('direct reuses cached signal results and delivers moved strings without allocating', t => {
    const mod = build(t, 'direct', `import { computed, createScope, event, scoped, store } from "std/reactivity";
import { read, share, writeWith } from "std/memory";
import { beginNoAllocations, endNoAllocations, beginNoStringClones, endNoStringClones } from "std/testing";
export native fn probe(): int {
    const scope = createScope();
    const values = store(["a", "b"]);
    const size = computed(() => values.get().length);
    const bus = event<string>();
    const total = share(0);
    scoped(scope, () => {
        bus.subscribe((text, current) => {
            writeWith(total, text, (sum, value) => { sum += value.length; });
        });
        const _ = values.inspect(v => {});
        if size.get() != 2 { panic("warmup"); }
        beginNoAllocations();
        beginNoStringClones();
        for (let i = 0; i < 256; i += 1) {
            const _ = values.inspect(v => { if v.length != 2 { panic("inspect"); } });
            if size.get() != 2 { panic("get"); }
            const a = match values.read(v => v.length) { Ok(n) => n, Err(_) => -1 };
            const b = match size.read(v => v) { Ok(n) => n, Err(_) => -1 };
            if a != 2 || b != 2 { panic("read"); }
            let value = i % 2 == 0 ? "first" : "next";
            bus.emitMove(value);
        }
        endNoStringClones();
        endNoAllocations();
    });
    const _ = scope.dispose();
    return read(total, n => n);
}`, { mvp: true, checks: true })
    assert.deepEqual(WebAssembly.Module.imports(mod), [
      { module: random, name: 'get-random-u64', kind: 'function' }
    ])
    const { probe, memory } = new WebAssembly.Instance(mod, {
      [random]: { 'get-random-u64': () => 521n }
    }).exports
    repeat(memory, 20, () => assert.equal(probe(), 1152))
  })
}
