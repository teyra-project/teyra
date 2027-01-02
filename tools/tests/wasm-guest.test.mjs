import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
const guest = { skip: !env.TEYRA_WIT_BINDGEN && 'build the optional WIT tool and set TEYRA_WIT_BINDGEN' }

function compileFixture(cwd, input, output) {
  const source = fileURLToPath(new URL('../../runtime/wasm-host/tests/' + input, import.meta.url))
  const result = spawnSync(env.WASM_TOOLS || 'wasm-tools', ['parse', source, '-o', output],
                           { cwd, env, encoding: 'utf8', timeout: 30000 })
  assert.equal(result.status, 0, result.error?.message ?? result.stderr)
}

function guestBackends(description, options, run) {
  for (const backend of ['llvm', 'direct']) {
    test(backend + ' ' + description, options, t => run(t, backend))
  }
}

function project(t, backend) {
  const flags = backend ? ['--wasm-backend', backend] : []
  const cwd = mkdtempSync(join(tmpdir(), 'teyra guest '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const write = (name, source) => writeFileSync(join(cwd, name), source + '\n')
  const run = (...args) => {
    const processEnv = { ...env }
    if (args[0] === 'run') delete processEnv.TEYRA_CLANG
    if (backend === 'direct') processEnv.TEYRA_CLANG = join(cwd, 'no-llvm-toolchain')
    return spawnSync(cli, args, { cwd, env: processEnv, encoding: 'utf8', timeout: 180000 })
  }
  const ok = (...args) => {
    const p = run(...args)
    assert.equal(p.status, 0, p.error?.message ?? p.stdout + p.stderr)
    return p.stdout.trim()
  }
  const fail = (pattern, ...args) => {
    const p = run(...args)
    assert.equal(p.status, 1, p.error?.message ?? p.stdout + p.stderr)
    assert.match(p.stderr + p.stdout, pattern)
  }
  const checkRelease = name => {
    const bytes = readFileSync(join(cwd, name + '.wasm'))
    for (const value of new Set([cwd, realpathSync(cwd)])) {
      assert.equal(bytes.includes(Buffer.from(value)), false, 'debug paths leaked into ' + name)
      assert.equal(bytes.includes(Buffer.from(value).toString('hex')), false,
                   'mangled build paths leaked into ' + name)
    }
    return bytes
  }
  const build = (name, ...args) => ['build', name + '.te', '--lib', '--target', 'wasm32-unknown-unknown',
                                   '--prod', ...flags, '-o', name + '.wasm', ...args]
  const core = name => {
    ok(...build(name))
    const binary = checkRelease(name)
    const module = new WebAssembly.Module(binary)
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    return new WebAssembly.Instance(module).exports
  }
  const component = (...args) => ok('component', ...args)
  const generate = (name = 'api', source = './main', ...world) => {
    component('bindings', 'world.wit', '--guest', source, ...world, '-o', name + '.te')
    component('build', name + '.te', '--wit', 'world.wit', ...world, '--guest', '--prod', ...flags, '-o', name + '.wasm')
    component('targets', name + '.wasm', '--wit', 'world.wit', ...world)
    checkRelease(name)
  }
  const invoke = (name, expr) => component('run', name + '.wasm', '--invoke', expr)
  const web = async (name, imports = {}) => {
    component('web', name + '.wasm', '-o', 'browser')
    write('browser/package.json', '{"type":"module"}')
    const { instantiate } = await import(pathToFileURL(join(cwd, 'browser/index.js')).href)
    const instance = await instantiate(file => WebAssembly.compile(readFileSync(join(cwd, 'browser', file))), imports)
    t.after(() => instance._util?.stop())
    return instance
  }
  return { cwd, write, run, ok, fail, build, core, component, generate, invoke, web }
}

const wasi = { skip: !env.WASI_SDK_PATH && 'needs WASI SDK' }

function wasiProgram(t) {
  const { cwd, write, ok, component, fail } = project(t)
  const build = (source, release = true, baseline = false) => {
    write('main.te', source)
    const features = baseline ? ['--wasm-features', 'none'] : []
    ok('build', 'main.te', '--target', 'wasm32-wasip1', ...features, ...(release ? ['--prod'] : []), '-o', 'main.wasm')
    const validate = ['validate', ...(baseline ? ['--features=mvp'] : []), 'main.wasm']
    const valid = spawnSync(env.WASM_TOOLS || 'wasm-tools', validate, { cwd, env, encoding: 'utf8' })
    assert.equal(valid.status, 0, valid.error?.message ?? valid.stderr)
    return new WebAssembly.Module(readFileSync(join(cwd, 'main.wasm')))
  }
  const imports = module => WebAssembly.Module.imports(module).map(item => {
    assert.equal(item.module, 'wasi_snapshot_preview1')
    assert.equal(item.kind, 'function')
    return item.name
  }).sort()
  const run = (expected, output = '') => {
    const p = spawnSync(env.TEYRA_WASMTIME || 'wasmtime', ['run', 'main.wasm'],
                        { cwd, env, encoding: 'utf8', timeout: 30000 })
    assert.equal(p.status, expected, p.error?.message ?? p.stderr)
    assert.equal(p.stderr, '')
    assert.equal(p.stdout, output)
  }
  const jco = (file, expected) => {
    const direct = env.TEYRA_JCO || 'jco'
    const command = /\.[cm]?js$/.test(direct) ? [env.TEYRA_NODE || process.execPath, direct] : [direct]
    const result = spawnSync(command[0], [...command.slice(1), 'run', file],
                             { cwd, env, encoding: 'utf8', timeout: 30000 })
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    assert.equal(result.stdout, expected)
  }
  return { build, imports, run, component, fail, write, jco }
}

test('WASI drains nested dispatch in order, retains the first error and accepts a new root', wasi, t => {
  const { build, imports, run } = wasiProgram(t)
  const source = readFileSync(new URL('../../compiler/tests/fixtures/wasi/dispatch.te', import.meta.url), 'utf8')
  assert.deepEqual(imports(build(source, true, true)), ['proc_exit'])
  run(0)
})

test('WASI drives borrowed async frames, including early errors and cancellation', wasi, t => {
  const { build, imports, run, component, write, fail } = wasiProgram(t)
  const fixture = file => readFileSync(
    new URL('../../tests/fixtures/asynchronous/scoped_async_' + file + '.te', import.meta.url), 'utf8')
  const module = build(fixture('owned_arguments'), true, true)
  assert.deepEqual(imports(module), ['clock_time_get', 'poll_oneoff', 'proc_exit'])
  run(0)
  component('build', 'main.te', '--wasi-command', '--prod', '-o', 'command.wasm')
  component('validate', 'command.wasm')
  assert.equal(component('run', 'command.wasm'), '')
  write('invalid.te', fixture('rejects_nested_mutation'))
  fail(/conflicting borrows/, 'check', 'invalid.te', '--target', 'wasm32-wasip1')
})

test('WASI needs no implicit clock for async entry, cancellation or a stalled root', wasi, t => {
  const { build, imports, run } = wasiProgram(t)
  const module = build(`import { deferred } from "std/tasks";
async fn main(): int {
    const gate = deferred<int>();
    gate.cancel();
    return await gate.future();
}`, false)
  assert.deepEqual(imports(module), ['proc_exit'])
  run(1)
  const stalled = build(`import { deferred } from "std/tasks";
async fn main(): int => await deferred<int>().future();`)
  assert.deepEqual(imports(stalled), ['proc_exit'])
  const instance = new WebAssembly.Instance(stalled, { wasi_snapshot_preview1: {
    proc_exit() { assert.fail('a stalled task returned an exit status') }
  } })
  assert.throws(() => instance.exports._start(), WebAssembly.RuntimeError)
})

test('WASI command shutdown runs active defers and context cleanup before proc_exit', wasi, t => {
  const { build, imports, run, component, jco } = wasiProgram(t)
  const module = build(`import { writeStdout } from "std/io";
import { Context } from "std/context";
import { clone } from "std/memory";
import { Deferred, deferred, sleep } from "std/tasks";
async fn parked(ready: Deferred<null>): void {
    defer { const _ = writeStdout("drop🪐"); }
    ready.resolve(null);
    await sleep(60000);
}
async fn main(): void {
    Context<int>.typed().initDefault(42, () => { const _ = writeStdout("close"); });
    const ready = deferred<null>();
    const child = parked(clone(ready));
    await ready.future();
    await sleep(2);
    const _ = writeStdout("done");
}`)
  assert.deepEqual(imports(module), ['clock_time_get', 'fd_write', 'poll_oneoff', 'proc_exit'])
  run(0, 'donedrop🪐close')
  component('build', 'main.te', '--wasi-command', '--prod', '-o', 'command.wasm')
  component('validate', 'command.wasm')
  assert.equal(component('run', 'command.wasm'), 'donedrop🪐close')
  jco('command.wasm', 'donedrop🪐close')
})

test('WASI preserves explicit exit codes and runs internal tasks from a synchronous main', wasi, t => {
  const { build, run, imports } = wasiProgram(t)
  build('import {sleep} from "std/tasks"; async fn main():int { await sleep(2); return 7; }', false)
  run(7)
  const module = build(`import { Poll, runReady } from "std/tasks";
import { SleepDeadlineRegistry } from "std/tasks/sleep_registry";
fn main(): int {
    let registry = SleepDeadlineRegistry.make();
    for (let i = 0; i < 64; i += 1) {
        registry.insert(u64((i * 23) % 64), u64(64 - i));
    }
    for (let i = 63; i >= 0; i -= 1) {
        if (registry.minimum() ?? u64(0)) != u64(64 - i) { return 31; }
        registry.remove(u64((i * 23) % 64));
    }
    if registry.size() != 0 { return 32; }
    const delta = 17;
    const add = async (n: int): int => n + delta;
    const task = add(5);
    const _ = runReady(4);
    return match task.poll() { Poll.Ready(value) => value, _ => 33 };
}`)
  assert.deepEqual(imports(module), ['proc_exit'])
  run(22)
})

test('WASI cancels parked timers in arbitrary order and retires a timed out receiver', wasi, t => {
  const { build, run, component, jco } = wasiProgram(t)
  build(`import { Channel, TimeoutResult, withTimeout } from "std/channel";
import { Future, sleep, nextSleepDeadline } from "std/tasks";
async fn main(): int {
    const inbox = match Channel<string>.make(1, 1) { Ok(c) => c, Err(e) => panic(e) };
    for (let i = 0; i < 64; i += 1) {
        let timers: Future<null>[] = [];
        for (let j = 0; j < 24; j += 1) {
            timers.pushMove(sleep(30000 + (j * 23) % 24));
        }
        await sleep(0);
        if nextSleepDeadline() == null { return 1; }
        for (let j = 0; j < 24; j += 1) {
            if !timers[(j * 5) % 24].cancel() { return 2; }
        }
        if nextSleepDeadline() != null { return 3; }
    }
    match await withTimeout(inbox.receive(), 1) {
        Ok(status) => { match status { TimeoutResult.TimedOut => {}, _ => {return 4;} } },
        Err(_) => { return 5; }
    }
    if nextSleepDeadline() != null || inbox.waitingReceivers() != 0 { return 6; }
    return 0;
}`)
  run(0)
  component('build', 'main.te', '--wasi-command', '--prod', '-o', 'command.wasm')
  component('validate', 'command.wasm')
  assert.equal(component('run', 'command.wasm'), '')
  jco('command.wasm', '')
})

test('WASI waits for the earliest live timer and checks Preview 1 events', wasi, t => {
  const { build, imports } = wasiProgram(t)
  const module = build(`import { sleep } from "std/tasks";
async fn main(): int {
    const late = sleep(9);
    const cancelled = sleep(1);
    const early = sleep(3);
    await sleep(0);
    if !cancelled.cancel() { return 41; }
    await early;
    await late;
    return 7;
}`)
  assert.deepEqual(imports(module), ['clock_time_get', 'poll_oneoff', 'proc_exit'])
  function invoke(fault) {
    const waits = []
    const exit = new Error('proc_exit')
    let now = 10000000000n
    const instance = new WebAssembly.Instance(module, { wasi_snapshot_preview1: {
      proc_exit(code) { assert.equal(code, 7); throw exit },
      clock_time_get(id, precision, output) {
        assert.equal(id, 1)
        assert.equal(precision, 1n)
        new DataView(instance.exports.memory.buffer).setBigUint64(output, now, true)
        return fault === 'clock' ? 1 : 0
      },
      poll_oneoff(input, output, count, written) {
        const view = new DataView(instance.exports.memory.buffer)
        assert.equal(count, 1)
        assert.equal(view.getUint8(input + 8), 0)
        assert.equal(view.getUint32(input + 16, true), 1)
        assert.equal(view.getUint16(input + 40, true), 0)
        const delay = view.getBigUint64(input + 24, true)
        waits.push(delay)
        assert.ok(waits.length <= 4)
        if (!fault && waits.length === 1) return 27 // EINTR
        now += waits.length === 2 ? delay - 1n : delay
        const cookie = view.getBigUint64(input, true)
        view.setBigUint64(output, fault === 'cookie' ? cookie + 1n : cookie, true)
        view.setUint16(output + 8, fault === 'error' ? 1 : 0, true)
        view.setUint8(output + 10, fault === 'kind' ? 1 : 0)
        view.setUint32(written, fault === 'count' ? 0 : 1, true)
        return fault === 'status' ? 1 : 0
      }
    } })
    assert.throws(() => instance.exports._start(), fault ? WebAssembly.RuntimeError : error => error === exit)
    if (!fault) assert.deepEqual(waits, [3000000n, 3000000n, 1n, 6000000n])
  }
  invoke()
  for (const fault of ['clock', 'status', 'error', 'count', 'cookie', 'kind']) invoke(fault)
})

guestBackends('a freestanding task can opt into WASI 0.3 monotonic clock waits', guest, (t, backend) => {
  const { write, generate, component } = project(t, backend)
  const fixture = suffix => readFileSync(
    new URL('../../runtime/wasm-host/tests/guest-clock.' + suffix, import.meta.url), 'utf8')
  write('world.wit', fixture('wit'))
  write('main.te', fixture('te'))
  generate()
  assert.equal(component('run', 'api.wasm', '--wasi', 'p3', '--invoke', 'verify(10)'), '10')
})

guestBackends('a feed guest fetches a batch, projects JSON in order and propagates errors', guest, async (t, backend) => {
  const { write, generate, component, invoke, web } = project(t, backend)
  const fixture = suffix => readFileSync(
    new URL('../../runtime/wasm-host/tests/guest-feed' + suffix, import.meta.url), 'utf8')
  write('world.wit', fixture('.wit'))
  write('source.te', fixture('-source.te'))
  write('reader.te', fixture('.te'))
  generate('provider', './source', '--world', 'source')
  generate('api', './reader', '--world', 'reader')
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  const headlines = pages => invoke('linked', 'headlines([' + pages + '])')
  assert.equal(headlines([1, 0, 1]), 'ok(["🪐", "Возвращение", "Intro", "🪐", "Возвращение"])')
  assert.equal(headlines([]), 'ok([])')
  assert.equal(headlines([0, 1, 2, 3, 4]), 'err("too many pages")')
  assert.equal(headlines([2, 1, 0]), 'err("missing title")')
  assert.equal(headlines([3, 0]), 'err("expected JSON value at UTF-16 offset 2")')
  assert.equal(headlines([0, 99, 1]), 'err("page not found")')

  // The CLI uses a fresh instance for each invocation. Reuse one composed
  // instance to verify that a cancelled batch never poisons the next call.
  const app = await web('linked')
  for (let i = 0; i < 32; i++) {
    const invalid = i % 2 ? 2 : 99
    const reason = invalid === 2 ? 'missing title' : 'page not found'
    await assert.rejects(app.headlines(new Uint32Array([invalid, 1, 0])), { payload: reason })
    assert.deepEqual(await app.headlines(new Uint32Array([0, 1])), ['Intro', '🪐', 'Возвращение'])
  }
})

guestBackends('a freestanding guest formats integer extrema and booleans without host imports', {}, (t, backend) => {
  const { write, core } = project(t, backend)
  write('format.te', `import { toString } from "std/text";
export native fn verify(n: int, low: i64, high: u64): int {
    if toString(n) != "-2147483648" || toString(0) != "0" { return 1; }
    if toString(low) != "-9223372036854775808" || toString(high) != "18446744073709551615" { return 2; }
    if toString(i8(-128)) != "-128" || toString(u8(255)) != "255" { return 3; }
    if toString(i16(-32768)) != "-32768" || toString(u16(65535)) != "65535" { return 4; }
    if toString(i32(-1)) != "-1" || toString(u32(4294967295)) != "4294967295" { return 5; }
    if toString(n < 0) != "true" || toString(n == 0) != "false" { return 6; }
    return 0;
}`)
  const { verify } = core('format')
  assert.equal(verify(-2147483648, -(1n << 63n), (1n << 64n) - 1n), 0)
})

guestBackends('recursive guest arrays clone and drop deeply without a growing call stack or heap', {}, (t, backend) => {
  const { write, core } = project(t, backend)
  // Keep the default stack. Result payload spills at every checked UTF-16
  // read previously made the parser trap before its JSON depth limit.
  write('tree.te', `import { clone, replace } from "std/memory";
import { parse, stringify } from "std/json";
import { repeat } from "std/text";

struct Node { label: string; children: Node[]; }

export native fn walk(depth: int): int {
    let tree: Node[] = [];
    for (let i = 0; i < depth; i += 1) {
        const node = new Node { label: i == 0 ? "🪐" : "branch", children: replace(tree, []) };
        tree.pushMove(node);
    }
    let snapshot = clone(tree);
    tree.clear();
    let seen = 0;
    while snapshot.length > 0 {
        if snapshot[0].label != (seen + 1 == depth ? "🪐" : "branch") { return -1; }
        const children = replace(snapshot[0].children, []);
        snapshot = children;
        seen += 1;
    }
    return seen;
}

export native fn roundtrip(depth: int, object: int): int {
    const left = object == 1 ? "{\\\"key\\\":" : "[";
    const right = object == 1 ? "}" : "]";
    const text = repeat(left, depth) + "\\\"界\\\"" + repeat(right, depth);
    const data = match parse(text) { Ok(value) => value, Err(_) => { return -1; } };
    const copy = clone(data);
    return match stringify(copy) { Ok(value) => value == text ? 1 : 0, Err(_) => -2 };
}`)
  const { walk, roundtrip, memory } = core('tree')
  assert.equal(walk(0), 0)
  const check = () => {
    assert.equal(walk(2048), 2048)
    for (const object of [0, 1]) {
      assert.equal(roundtrip(128, object), 1)
      assert.equal(roundtrip(129, object), -1)
    }
  }
  check()
  const bytes = memory.buffer.byteLength
  for (let i = 0; i < 8; i++) check()
  assert.equal(memory.buffer.byteLength, bytes)
})

guestBackends('owned records and UTF-16 arrays round trip, including unpaired units and invalid indices', {}, (t, backend) => {
  const { write, core } = project(t, backend)
  write('types.te', 'import { Packet } from "./units";\n' +
    'export fn sample(item: Packet): u32 => item.steps[0] + u32(item.name.length);')
  write('units.te', [
    'import { fromCodeUnits, codeUnitAt } from "std/text";',
    'import { sample } from "./types";',
    'export struct Packet { name: string; steps: u32[]; }',
    'export native fn unit(n: u32, index: i32): u32 {',
    '    const chars = [u16(n), u16(0), u16(65)];',
    '    const text = fromCodeUnits(chars);',
    '    return match codeUnitAt(text, int(index)) {',
    '        Ok(value) => sample(new Packet { name: text, steps: [u32(value)] }),',
    '        Err(e) => u32(e.length)',
    '    };',
    '}'
  ].join('\n'))
  const { unit, memory } = core('units')
  assert.equal(unit(10, 1), 3)
  assert.equal(unit(10, 2), 68)
  const size = memory.buffer.byteLength
  for (let i = 0; i < 100000; i++) {
    assert.equal(unit(i & 65535, 0), (i & 65535) + 3)
    if (i % 64 === 0) assert.equal(unit(10, i % 128 === 0 ? -1 : 3), 'code unit index out of bounds'.length)
  }
  assert.equal(memory.buffer.byteLength, size)
})

guestBackends('the guest arena never grants access outside live call storage', {}, (t, backend) => {
  const { write, core, build, fail } = project(t, backend)
  write('arena.te', [
    'import native fn allocate(size: u32): u32 from "wasm/teyra.cabi" as "allocate";',
    'import native fn get(offset: u32): u32 from "wasm/teyra.cabi" as "load32";',
    'import native fn put(offset: u32, value: u32): void from "wasm/teyra.cabi" as "store32";',
    'import native fn rewind(top: u32): void from "wasm/teyra.cabi" as "rewind";',
    'import native fn resize(p: u32, old: u32, align: u32, n: u32): u32 from "wasm/teyra.cabi" as "resize";',
    'export native fn alloc(n: u32): u32 => unsafe allocate(n);',
    'export native fn read(p: u32): u32 => unsafe get(p);',
    'export native fn write(p: u32, v: u32): void => unsafe put(p, v);',
    'export native fn restore(n: u32): void => unsafe rewind(n);',
    'export native fn grow(p: u32, n: u32, a: u32): u32 => unsafe resize(p, n, a, u32(12));',
  ].join('\n'))
  const api = core('arena')
  const trap = f => assert.throws(f, WebAssembly.RuntimeError)
  const p = api.alloc(4)
  assert.equal(p % 8, 0)
  api.write(p, 42)
  trap(() => api.read(0))
  trap(() => api.read(-1))
  trap(() => api.read(p - 1))
  trap(() => api.write(p + 1, 88))
  trap(() => api.restore(5))
  trap(() => api.grow(p, 5, 4))
  trap(() => api.grow(p, 4, 3))
  trap(() => api.alloc(-1))
  const q = api.grow(p, 4, 4)
  assert.equal(api.read(q), 42)
  assert.equal(api.read(q + 4), 0)
  api.restore(0)
  trap(() => api.read(p))
  assert.equal(api.read(api.alloc(4)), 0)
  write('wrong.te', 'import native fn bad(p:u32):f32 from "wasm/teyra.cabi" as "load32";\n' +
    'export native fn read(p:u32):f32 => unsafe bad(p);')
  fail(/load32 requires/, ...build('wrong'))
  write('end.te', 'import native fn bad(p:u32):void from "wasm/teyra.cabi" as "runtimeEnd";\n' +
    'export native fn close() { unsafe bad(0); }')
  fail(/runtimeEnd requires/, ...build('end'))
  write('bad.te', 'import native fn bad(n:u32):u32 from "wasm/teyra.cabi" as "load99";\n' +
    'export native fn read(n:u32):u32 => unsafe bad(n);')
  fail(/unknown wasm\/teyra\.cabi operation/, ...build('bad'))
})

guestBackends('guest UTF-8 does not expand an invalid result slot or publish partial bytes', {}, (t, backend) => {
  const { write, core } = project(t, backend)
  write('slot.te', `
import { readGuestUtf8, lowerGuestUtf8 } from "std/interop/wasm/guest";
import { fromCodeUnits } from "std/text";
import native fn allocate(size: u32): u32 from "wasm/teyra.cabi" as "allocate";
import native fn mark(): u32 from "wasm/teyra.cabi" as "mark";
export native fn alloc(n: u32): u32 => unsafe allocate(n);
export native fn used(): u32 => unsafe mark();
export native fn get(p: u32, n: u32): u32 {
    const value = unsafe readGuestUtf8(p, n);
    return u32(value.length);
}
export native fn put(record: u32, bad: bool) {
    const value = bad ? fromCodeUnits([u16(97), u16(0xd800)]) : "a🪐界";
    unsafe lowerGuestUtf8(record, &value);
}`)
  const { alloc, get, put, used, memory } = core('slot')
  const start = alloc(9)
  const record = start + 1
  const data = () => new DataView(memory.buffer)
  data().setBigUint64(record, 0xaabbccdd11223344n, true)
  const before = used()
  assert.equal(get(-1, 0), 0)
  for (const action of [
    () => get(start, 10), () => get(start, 0xffffffff), () => get(-1, 2),
    () => put(record, 1), () => put(record + 1, 0), () => put(-4, 0)
  ]) {
    assert.throws(action, WebAssembly.RuntimeError)
    assert.equal(used(), before)
    assert.equal(data().getBigUint64(record, true), 0xaabbccdd11223344n)
  }
  put(record, 0)
  const address = data().getUint32(record, true)
  assert.equal(data().getUint32(record + 4, true), 8)
  assert.deepEqual(new Uint8Array(memory.buffer, address, 8), new TextEncoder().encode('a🪐界'))
  assert.equal(get(address, 8), 4)
})

guestBackends('guest UTF-16 copies validate both ends before accessing the transfer arena', {}, (t, backend) => {
  const { cwd, ok, write, build } = project(t, backend)
  write('text.te', `
import { readGuestUtf16, writeGuestUtf16 } from "std/interop/wasm/guest";
import native fn alloc(n: u32): u32 from "wasm/teyra.cabi" as "allocate";
import native fn rewind(n: u32): void from "wasm/teyra.cabi" as "rewind";
export native fn allocate(n: u32): u32 => unsafe alloc(n);
export native fn reset(): void => unsafe rewind(u32(0));
export native fn copy(src: u32, count: u32, dest: u32): u32 {
    const text = unsafe readGuestUtf16(src, count);
    unsafe writeGuestUtf16(dest, &text);
    return u32(text.length);
}`)
  for (const features of (backend === 'direct' ? ['none', 'bulk-memory'] : ['bulk-memory'])) {
    ok(...build('text', '--wasm-features', features))
    const module = new WebAssembly.Module(readFileSync(join(cwd, 'text.wasm')))
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    const { memory, allocate, copy, reset } = new WebAssembly.Instance(module).exports
    const trap = f => assert.throws(f, WebAssembly.RuntimeError)
    const p = allocate(131072)
    // Exercise the maximum count, an odd offset, embedded zeroes and lone
    // surrogates. Partially overlapping destinations must see an owned copy.
    const bytes = () => new Uint8Array(memory.buffer, p, 131072)
    bytes().fill(0x53)
    const raw = [0, 0xd8, 0, 0, 0, 0xdc, 0x3d, 0xd8, 0x80, 0xde]
    bytes().set(raw, 1)
    assert.equal(copy(p + 1, 5, p + 3), 5)
    assert.deepEqual([...bytes().slice(3, 13)], raw)
    const full = bytes().slice()
    assert.equal(copy(p, 65536, p), 65536)
    assert.deepEqual(bytes(), full)
    assert.equal(copy(-1, 0, -1), 0)
    const size = memory.buffer.byteLength
    for (let i = 0; i < 256; i++) assert.equal(copy(p, 128, p), 128)
    assert.equal(memory.buffer.byteLength, size)
    for (const start of [0, -1, -3, p - 1, p + 131069]) {
      trap(() => copy(start, 2, p))
      trap(() => copy(p, 2, start))
      assert.deepEqual(bytes(), full)
    }
    for (const count of [65537, -1, 0x80000001]) trap(() => copy(p, count, p))
    reset()
    trap(() => copy(p, 1, p))
  }
})

test('direct guest allocation keeps live bytes separate from values and clears rewound storage', t => {
  const { cwd, ok, write, build } = project(t, 'direct')
  write('memory.te', `
import native fn allocate(n: u32): u32 from "wasm/teyra.cabi" as "allocate";
import native fn resize(p: u32, old: u32, alignment: u32, n: u32): u32 from "wasm/teyra.cabi" as "resize";
import native fn rewind(p: u32): void from "wasm/teyra.cabi" as "rewind";
import native fn mark(): u32 from "wasm/teyra.cabi" as "mark";
import native fn put(p: u32, v: u64): void from "wasm/teyra.cabi" as "store64";
import native fn get(p: u32): u64 from "wasm/teyra.cabi" as "load64";
export native fn alloc(n: u32): u32 => unsafe allocate(n);
export native fn change(p: u32, old: u32, a: u32, n: u32): u32 => unsafe resize(p, old, a, n);
export native fn rewindTo(p: u32): void => unsafe rewind(p);
export native fn used(): u32 => unsafe mark();
export native fn read(p: u32): u64 => unsafe get(p);
export native fn write(p: u32, v: u64): void => unsafe put(p, v);
export native fn verify(): bool {
    let labels = ["🪐", "Привет"];
    const combined = labels[0] + labels[1];
    labels.push(combined);
    return labels[2] == "🪐Привет";
}`)
  for (const features of ['none', 'bulk-memory']) {
    ok(...build('memory', '--wasm-features', features))
    const module = new WebAssembly.Module(readFileSync(join(cwd, 'memory.wasm')))
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    const api = new WebAssembly.Instance(module).exports
    const trap = f => assert.throws(f, WebAssembly.RuntimeError)
    assert.equal(api.used(), 0)
    const limit = 131072
    const p = api.alloc(limit)
    assert.equal(api.used(), limit)
    api.write(p, 41n)
    api.write(p + limit - 8, 77n)
    trap(() => api.alloc(1))
    trap(() => api.read(p + limit - 7))
    trap(() => api.change(p, -1, 1, 8))
    trap(() => api.change(p, 8, 0, 1))
    trap(() => api.change(p, 8, 16, 1))
    assert.equal(api.used(), limit)
    assert.equal(api.verify(), 1)
    assert.equal(api.read(p), 41n)
    assert.equal(api.read(p + limit - 8), 77n)
    api.rewindTo(0)
    assert.equal(api.change(0, 0, 8, 9), p)
    assert.equal(api.used(), 9)
    assert.equal(api.read(p), 0n)
    api.write(p + 1, 0x7f00665544332211n)
    assert.equal(api.change(p, 9, 8, 4), p)
    const q = api.change(p, 9, 8, 17)
    assert.equal(q, p + 16)
    assert.equal(api.read(q + 1), 0x7f00665544332211n)
    assert.equal(api.read(q + 9), 0n)
    api.rewindTo(9)
    trap(() => api.read(q))
    assert.equal(api.alloc(17), q)
    assert.equal(api.read(q + 1), 0n)
    assert.equal(api.read(p + 1), 0x7f00665544332211n)
  }
})

guestBackends('canonical guest calls return owned text, records and lists with post-return cleanup', guest, async (t, backend) => {
  const { write, generate, invoke, web, fail } = project(t, backend)
  write('world.wit', `package bench:wire;
interface model {
  record input { name: string, steps: list<u32> }
}
world app {
  use model.{input};
  export transform: func(value: input) -> input;
  export echo: func(value: string) -> string;
  export scalar: func(value: char) -> char;
  export ping: func() -> u32;
}`)
  write('main.te', `import { Input } from "./api";

export fn transform(value: Input): Input {
    let output = value;
    output.steps.push(u32(output.name.length));
    return output;
}

export fn echo(value: string): string => value + "!";
export fn scalar(value: string): string => value;
export fn ping(): u32 => u32(42);`)
  fail(/relative Teyra module/, 'component', 'bindings', 'world.wit', '--guest', './user";')
  fail(/generated by/, 'component', 'build', 'main.te', '--wit', 'world.wit', '--guest', '-o', 'bad.wasm')
  generate()
  assert.equal(invoke('api', 'ping()'), '42')
  assert.equal(invoke('api', 'echo("Тейра 🪐")'), '"Тейра 🪐!"')
  const api = await web('api')
  assert.equal(api.scalar('🪐'), '🪐')
  assert.equal(api.scalar('Ж'), 'Ж')
  assert.equal(api.echo('a\0b'), 'a\0b!')
  for (let i = 0; i < 4096; i++) {
    const name = 'Тейра 🪐\0' + i
    const received = api.transform({ name, steps: new Uint32Array([i, 0xffffffff]) })
    assert.equal(received.name, name)
    assert.deepEqual([...received.steps], [i, 0xffffffff, name.length])
  }
})

guestBackends('canonical sums, flags, signed subwords and records preserve payload bits across a joined lane', guest, async (t, backend) => {
  const { write, generate, web } = project(t, backend)
  write('world.wit', `package bench:sum;
interface items {
    enum color { red, green, blue }
    flags modes { bold, italic, underline }
    variant signal { empty, number(f64), label(string), count(u64), offset(s8) }
    record input {
        shade: color,
        modes: modes,
        pick: option<signal>,
        pair: tuple<s32, f32>,
        sequence: list<string>,
    }
}
world app {
    use items.{input,signal};
    export echo: func(value: input) -> input;
    export classify: func(value: signal) -> result<signal,string>;
    export describe: func(value: list<input>) -> list<input>;
    export scale: func(a: f64, b: f32, c: s8, d: u8, e: s16, f: u16, g: bool, h: s64) -> s8;
}`)
  write('main.te', `import { Input, Signal } from "./api";
export fn echo(value: Input): Input => value;
export fn classify(value: Signal): Result<Signal, string> => Ok(value);
export fn describe(value: Input[]): Input[] => value;
export fn scale(a: float, b: f32, c: i8, d: u8, e: i16, f: u16, g: bool, h: i64): i8 => c;`)
  generate()
  const api = await web('api')
  assert.equal(api.scale(1, 2, -88, 222, -1000, 41000, true, -5n), -88)
  const modes = { bold: true, italic: false, underline: true }
  const values = [
    { tag: 'empty' }, { tag: 'number', val: -0 }, { tag: 'offset', val: -99 },
    { tag: 'count', val: (1n << 64n) - 1n }, { tag: 'label', val: '👍э' }
  ]
  const items = values.map(pick => ({ shade: 'blue', modes, pick, pair: [-33, 1.5], sequence: ['a', '', '🌑'] }))
  for (const item of items) {
    assert.deepEqual(api.echo(item), item)
    assert.deepEqual(api.classify(item.pick), item.pick)
  }
  assert.deepEqual(api.describe(items), items)
})

guestBackends('a generated import can return an owned list, unused imports need no host implementation', guest, async (t, backend) => {
  const { write, generate, web } = project(t, backend)
  write('world.wit', `package bench:flow;
interface case {
    record entry { name: string, enabled: bool }
    process: func(items: list<entry>) -> result<list<entry>,string>;
    unused: func() -> string;
}
world app {
    import case;
    use case.{entry};
    export flow: func(items: list<entry>) -> result<list<entry>,string>;
}`)
  write('main.te', `import { Entry, caseProcess } from "./api";
export fn flow(items: Entry[]): Result<Entry[], string> => caseProcess(items);`)
  generate()
  const api = await web('api', {
    'bench:flow/case': {
      process(items) { return items.map(({ name, enabled }) => ({ name: name + '💡', enabled: !enabled })) }
    }
  })
  for (let i = 0; i < 1024; i++) {
    assert.deepEqual(api.flow([{ name: 'A', enabled: true }]), [{ name: 'A💡', enabled: false }])
  }
})

guestBackends('a generated guest executes indirect parameters, fixed-size lists and maps', guest, (t, backend) => {
  const { write, generate, invoke, build, ok, cwd } = project(t, backend)
  write('world.wit', `package bench:indirect;
interface records {
    record big { n0: u32, n1: u32, n2: u32, n3: u32, n4: u32, n5: u32, n6: u32, n7: u32, n8: u32, n9: u32, n10: u32, n11: u32, n12: u32, n13: u32, n14: u32, n15: u32, n16: u32, n17: u32 }
}
world app {
    use records.{big};
    export large: func(recorded: big) -> big;
    export check: func(v: list<u16, 3>) -> list<u16, 3>;
    export dictionary: func(v: map<string, string>) -> map<string, string>;
}`)
  write('main.te', `import { Big, WitMapEntry } from "./api";
export fn large(recorded: Big): Big => recorded;
export fn check(v: u16[]): u16[] => v;
export fn dictionary(v: WitMapEntry[]): WitMapEntry[] => v;`)
  generate()
  const record = '{' + Array.from({ length: 18 }, (_, i) => `n${i}: ${i}`).join(', ') + '}'
  assert.equal(invoke('api', `large(${record})`), record)
  assert.equal(invoke('api', 'dictionary({"a": "🪐"})'), '{"a": "🪐"}')
  // The CLI WAVE parser does not yet accept fixed lists. Call the same
  // adapter directly to check each lane and its alignment, including 0xffff.
  ok(...build('api').slice(0, -1), 'flat.wasm')
  const bytes = readFileSync(join(cwd, 'flat.wasm'))
  const { memory, teyraGuest1, teyraPost1 } = new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports
  const address = teyraGuest1(0, 65535, 257)
  const data = new DataView(memory.buffer, address, 6)
  assert.deepEqual([0, 2, 4].map(i => data.getUint16(i, true)), [0, 65535, 257])
  teyraPost1(address)
})

guestBackends('resource identities survive transfer to a second Teyra guest, with nested borrowed handles', guest, async (t, backend) => {
  const { write, component, generate, invoke, web } = project(t, backend)
  write('world.wit', `package bench:handles;
interface tickets {
    resource ticket {
        constructor(num: u32);
        number: func() -> u32;
    }
    swap: func(t: ticket) -> ticket;
    read: func(t: borrow<ticket>) -> u32;
}
world provider {
    export tickets;
}
world client {
    import tickets;
    export get: func(n: u32) -> u32;
}
world borrows {
    import tickets;
    use tickets.{ticket};
    export nested: func(a: list<borrow<ticket>>) -> u32;
}`)
  write('provider-impl.te', `import { Ticket, BorrowedTicket } from "./provider";

export fn ticketsConstructorTicket(num: u32): Ticket => Ticket.fromRepresentation(num);
export fn ticketsMethodTicketNumber(t: BorrowedTicket): u32 => t.representation();
export fn ticketsRead(t: BorrowedTicket): u32 => t.representation();
export fn ticketsSwap(t: Ticket): Ticket => t;
export fn destroyTicket(representation: u32) {}`)
  write('client-impl.te', `import { ticketsConstructorTicket, ticketsMethodTicketNumber, ticketsRead, ticketsSwap } from "./client";

export fn get(n: u32): u32 {
    const t = ticketsSwap(ticketsConstructorTicket(n));
    const borrow = t.borrow();
    const x = ticketsMethodTicketNumber(borrow);
    const y = ticketsRead(borrow);
    t.release();
    return x + y;
}`)
  generate('provider', './provider-impl', '--world', 'provider')
  generate('client', './client-impl', '--world', 'client')
  component('plug', 'client.wasm', '--plug', 'provider.wasm', '-o', 'composed.wasm')
  assert.equal(invoke('composed', 'get(21)'), '42')

  write('borrows-impl.te', `import { BorrowedTicket, ticketsRead } from "./borrows";

export fn nested(items: BorrowedTicket[]): u32 => ticketsRead(items[0]);`)
  generate('borrows', './borrows-impl', '--world', 'borrows')
  class Ticket {
    constructor(n) { this.n = n }
  }
  const api = await web('borrows', { 'bench:handles/tickets': { Ticket, read: t => t.n, swap: t => t } })
  const ticket = new Ticket(42)
  for (let i = 0; i < 64; i++) assert.equal(api.nested([ticket]), 42)
})

for (const encoding of ['utf16', 'utf8']) test('embedded WIT wrapping agrees with the CLI for ' + encoding, {
  skip: guest.skip || (!env.TEYRA_WASM_PROVIDER && 'set TEYRA_WASM_PROVIDER')
}, t => {
  const { cwd, write, ok, component, build } = project(t)
  const channel = encoding === 'utf8'
  write('world.wit', `package bench:wire;
interface model {
  record input { name: string, steps: list<u32> }
}
world app {
  use model.{input};
  export transform: func(value: input) -> input;
  export echo: func(value: string) -> string;
  export scalar: func(value: char) -> char;
  export ping: func() -> u32;
  ${channel ? 'export release: func(input: future<list<string>>);' : ''}
}`)
  write('main.te', `import { Input${channel ? ', WitFuture' : ''} } from "./api";

export fn transform(value: Input): Input {
    let output = value;
    output.steps.push(u32(output.name.length));
    return output;
}

export fn echo(value: string): string => value + "!";
export fn scalar(value: string): string => value;
export fn ping(): u32 => u32(42);
${channel ? 'export fn release(input: WitFuture) { input.release(); }' : ''}`)
  component('bindings', 'world.wit', '--guest', './main', '-o', 'api.te')
  assert.equal(readFileSync(join(cwd, 'api.te'), 'utf8').split('\n')[0], '// @teyra-wit-guest v1 ' + encoding)
  ok(...build('api'))
  write('use.te', `import { openWasmHost, WitContract } from "std/interop/wasm/runtime";
import { Json } from "std/json";
import { args } from "std/process";
import { readBytes, readText } from "std/fs";
import { eprint } from "std/io";

fn run(): Result<int, string> {
    const input = args()?;
    const host = unsafe openWasmHost(input[0])?;
    defer { host.close(); }
    const contract = new WitContract { source: readText("world.wit")?, guestModule: "./main" };
    const generated = host.bindings(contract)?;
    if generated != readText("api.te")? { return Err("guest code differs from the CLI"); }
    const core = readBytes("api.wasm")?;
    const component = host.component(core, contract)?;
    const _ = host.targets(component, contract)?;
    const module = host.load("reader", component)?;
    for (let i = 0; i < 512; i += 1) {
        const out = module.call("echo", [Json.String("Тейра 🪐")])?;
        match &out[0] {
            Json.String(value) => { if value != "Тейра 🪐!" { return Err("unexpected guest text"); } },
            _ => { return Err("expected a string"); }
        }
    }
    return Ok(0);
}

fn main(): int => match run() {
    Ok(code) => code,
    Err(error) => { eprint(error); 1 }
};`)
  ok('run', 'use.te', '--memory-check', '--', env.TEYRA_WASM_PROVIDER)
})

guestBackends('async exports use task.return, including strings in the browser bindings', guest, async (t, backend) => {
  const { cwd, write, component, generate, invoke, web } = project(t, backend)
  write('world.wit', `package test:task;
world operations {
  export echo: async func(s: string) -> string;
  export double: async func(n: u32) -> u32;
}`)
  write('main.te', `export fn echo(s: string): string => s;
export fn double(n: u32): u32 => n * 2;`)
  generate()
  assert.match(component('wit', 'api.wasm'), /export double: async func/)
  assert.equal(invoke('api', 'double(21)'), '42')
  assert.equal(invoke('api', 'echo("Ю🪐")'), '"Ю🪐"')
  const printed = spawnSync(env.WASM_TOOLS || 'wasm-tools', ['print', 'api.wasm'],
                            { cwd, env, encoding: 'utf8', timeout: 30000, maxBuffer: 8388608 })
  assert.equal(printed.status, 0, printed.error?.message ?? printed.stderr)
  assert.match(printed.stdout, /\(canon task\.return /)
  assert.match(printed.stdout, /\(canon lift .* async \(callback /)
  const api = await web('api')
  assert.equal(await api.double(21), 42)
  for (let i = 0; i < 128; i++) assert.equal(await api.echo('Ю🪐' + i), 'Ю🪐' + i)
})

guestBackends('a scoped await evaluates owned arguments before reserving its child', guest, async (t, backend) => {
  const { write, generate, invoke, web, fail, core } = project(t, backend)
  const fixture = file => readFileSync(
    new URL('../../tests/fixtures/asynchronous/scoped_async_' + file + '.te', import.meta.url), 'utf8')
  write('world.wit', 'package tests:scoped; world app { export verify: async func() -> u32; }')
  write('main.te', fixture('owned_arguments'))
  generate()
  assert.equal(invoke('api', 'verify()'), '0')
  const instance = await web('api')
  for (let i = 0; i < 32; i++) assert.equal(await instance.verify(), 0)
  write('probe.te', fixture('owned_arguments').replace(/^async fn main.*$/m,
    'export native fn test():bool => verify().cancel();'))
  const probe = core('probe')
  for (let i = 0; i < 32; i++) assert.equal(probe.test(), 1)
  for (const [file, reason] of [
    ['rejects_temporary_owner', /exact local storage for a borrow/],
    ['rejects_nested_mutation', /conflicting borrows/],
    ['rejects_hidden_loan', /reference-free storage/],
    ['rejects_moved_loan', /reference-free storage/],
    ['mut_rejects_overlap', /conflicting borrows/],
    ['rejects_indexed_owner', /without indexing or dereference/]
  ]) {
    write('invalid.te', fixture(file))
    fail(reason, 'check', 'invalid.te', '--target', 'wasm32-unknown-unknown')
  }
  for (const [argumentsText, reason] of [
    ['target: value, item: value', /cannot move a value while it is borrowed/],
    ['item: value, target: value', /was moved and is no longer available/]
  ]) {
    write('alias.te', `async fn take(target: &mut string, item: &move string): int {
    target = item;
    return target.length;
}
async fn main(): int {
    let value = "owned";
    return await take(${argumentsText});
}`)
    for (const target of [[], ['--target', 'wasm32-unknown-unknown'], ['--target', 'wasm32-wasip1']]) {
      fail(reason, 'check', 'alias.te', ...target)
    }
  }
})

guestBackends('generic stream consumers preserve mutable loans and cancel one nested async chain', guest, async (t, backend) => {
  const { write, generate, invoke, component, web } = project(t, backend)
  write('world.wit', `package tests:fanout;
world source {
    export open: func() -> stream<string>;
    export send: async func(text: string) -> bool;
}
world service {
    import open: func() -> stream<string>;
    import send: async func(text: string) -> bool;
    export collect: async func(label: string) -> result<string, string>;
}`)
  write('source.te', `import { Context } from "std/context";
import { WitStream, WitStreamWriter, WitStreamWrite } from "./provider";
export fn open(): WitStream {
    let pair = WitStream.pipe();
    Context<WitStreamWriter>.typed().initDefault(pair.takeWriter(), () => {});
    return pair.takeReader();
}

export async fn send(text: string): bool {
    const slot = Context<WitStreamWriter>.typed();
    const writer = slot.require();
    slot.clearDefault();
    const sent = await writer.writeAsync(text);
    return match sent.close() {
        WitStreamWrite.Sent => true,
        WitStreamWrite.Last => true,
        _ => false
    };
}`)
  generate('provider', './source', '--world', 'source')
  write('main.te', `import { WitStream, WitStreamRead, WitStreamReadDone, WitStreamWrite, open, sendAsync } from "./api";
import { Future, ownFuture, sleep } from "std/tasks";
import { clone, read, share, write } from "std/memory";
import { toString } from "std/text";

struct Summary {
    values: string[] = [];
}

async fn transform<T, U>(value: T, apply: fn(T): Future<U>): U => await apply(value);

async fn decodeOne<T, U>(pending: Future<T>, decode: fn(T): Future<U>): U {
    const item = await pending;
    return await transform(item, decode);
}

async fn append<T>(
    target: &mut T[],
    input: Future<Result<T, string>>,
    finished: Shared<int>
): Result<null, string> {
    defer { write(finished, n => { n += 1; }); }
    const title = (await ownFuture(input))?;
    target.push(title);
    await sleep(0);
    target.push(title);
    return Ok(null);
}

async fn consume(input: WitStream, label: string, finished: Shared<int>): Result<string, string> {
    defer { write(finished, n => { n += 10; }); }
    let summary = new Summary {};
    const decode = async(done: WitStreamReadDone): Result<string, string> => {
        const raw = match done.release() {
            WitStreamRead.Value(text) => text,
            WitStreamRead.Last(text) => text,
            _ => { return Err("closed"); }
        };
        const decorate = async(value: string): string => {
            await sleep(0);
            return label + value;
        };
        return Ok(await transform(raw, decorate));
    };
    (await append(summary.values, decodeOne(input.readAsync(), decode), clone(finished)))?;
    return Ok(summary.values[0] + "/" + toString(summary.values[1].length));
}

export async fn collect(label: string): Result<string, string> {
    const finished = share(0);
    let parked = WitStream.pipe();
    const job = consume(open(), label, clone(finished));
    const abandoned = consume(parked.takeReader(), "unused", clone(finished));
    const other = parked.takeWriter();
    for (let i = 0; i < 4; i += 1) { await sleep(0); }
    if !abandoned.cancel() || abandoned.cancel() { return Err("cancel"); }
    const discarded = await other.writeAsync("discarded");
    match discarded.close() {
        WitStreamWrite.Closed => {},
        _ => { return Err("reader still open"); }
    }
    if !(await sendAsync("🪐")) { return Err("sender"); }
    const text = (await job)?;
    if read(finished, n => n) != 22 { return Err("cleanup"); }
    return Ok(text);
}`)
  generate('api', './main', '--world', 'service')
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  assert.equal(invoke('linked', 'collect("界")'), 'ok("界🪐/3")')
  const api = await web('linked')
  for (const label of ['界', 'λ', 'a\0🪐', '']) {
    assert.equal(await api.collect(label), label + '🪐/' + (label.length + 2))
  }
})

guestBackends('root futures and interface streams share one nested string ABI', guest, async (t, backend) => {
  const { cwd, write, generate, invoke, component, fail, web } = project(t, backend)
  write('world.wit', `package tests:encoding;
interface events {
    open: func() -> stream<result<list<string>, string>>;
}
world sender {
    export events;
    export reply: func() -> future<result<list<string>, string>>;
    export send: async func(name: string) -> bool;
}
world relay {
    import events;
    import reply: func() -> future<result<list<string>, string>>;
    import send: async func(name: string) -> bool;
    export verify: async func(name: string) -> result<list<string>, string>;
}`)
  write('source.te', `import {
    WitStream, WitStreamWriter, WitStreamWrite, WitFuture, WitFutureWriter, WitFutureWrite
} from "./provider";
import { Context } from "std/context";
export fn eventsOpen(): WitStream {
    let stream = WitStream.pipe();
    Context<WitStreamWriter>.typed().initDefault(stream.takeWriter(), () => {});
    return stream.takeReader();
}
export fn reply(): WitFuture {
    let future = WitFuture.pipe();
    Context<WitFutureWriter>.typed().initDefault(future.takeWriter(), () => {});
    return future.takeReader();
}
export async fn send(name: string): bool {
    const first = Context<WitFutureWriter>.typed();
    const second = Context<WitStreamWriter>.typed();
    const writer = first.require();
    const output = second.require();
    first.clearDefault();
    second.clearDefault();
    const sent = await writer.writeAsync(Ok(["", name, "界🪐"]));
    match sent.close() {
        WitFutureWrite.Sent => {},
        _ => { return false; }
    }
    const written = await output.writeAsync(Err(name + "✓"));
    return match written.close() {
        WitStreamWrite.Sent => true,
        WitStreamWrite.Last => true,
        _ => false
    };
}`)
  generate('provider', './source', '--world', 'sender')
  write('main.te', `import {
    WitStreamRead, WitFutureRead, eventsOpen, reply, sendAsync
} from "./api";
export async fn verify(name: string): Result<string[], string> {
    const source = reply();
    const reader = eventsOpen();
    const waiting = source.readAsync();
    const reading = reader.readAsync();
    if !(await sendAsync(name)) { return Err("sender"); }
    const result = await waiting;
    const values = match result.release() {
        WitFutureRead.Value(payload) => payload,
        _ => { return Err("future read"); }
    };
    const received = await reading;
    const extra = match received.release() {
        WitStreamRead.Value(payload) => payload,
        WitStreamRead.Last(payload) => payload,
        _ => { return Err("stream read"); }
    };
    let items = values?;
    match extra {
        Err(text) => { items.push(text); },
        Ok(_) => { return Err("wrong case"); }
    }
    return Ok(items);
}`)
  generate('api', './main', '--world', 'relay')
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  const source = readFileSync(join(cwd, 'api.te'), 'utf8')
  assert.match(source, /^\/\/ @teyra-wit-guest v1 utf8\n/)
  write('bad.te', source.replace('v1 utf8', 'v1 utf8 --world other'))
  fail(/generated by/, 'component', 'build', 'bad.te', '--wit', 'world.wit', '--guest', '-o', 'bad.wasm')
  for (const name of ['🪐', '東京', '']) {
    assert.equal(invoke('linked', `verify("${name}")`), `ok(["", "${name}", "界🪐", "${name}✓"])`)
  }
  const app = await web('linked')
  assert.deepEqual(await app.verify('a\0🪐'), ['', 'a\0🪐', '界🪐', 'a\0🪐✓'])
})

guestBackends('the UTF-8 adapter validates the entire scalar before returning owned text', guest, (t, backend) => {
  const { write, component, core } = project(t, backend)
  // A root channel selects UTF-8. Dead-code elimination removes the unused
  // import so the core can be called directly with malformed wire data.
  write('world.wit', `package tests:strict;
world app {
    import unused: func() -> future<string>;
    export echo: func(value: string) -> string;
    export invalid: func() -> string;
}`)
  write('main.te', `import { fromCodeUnits } from "std/text";
export fn echo(value: string): string => value;
export fn invalid(): string => fromCodeUnits([u16(55296)]);`)
  component('bindings', 'world.wit', '--guest', './main', '-o', 'api.te')
  const { memory, cabi_realloc, teyraGuest0, teyraGuest1, teyraPost0 } = core('api')
  const echo = bytes => {
    const address = cabi_realloc(0, 0, 1, bytes.length)
    new Uint8Array(memory.buffer, address, bytes.length).set(bytes)
    const reply = teyraGuest0(address, bytes.length)
    const result = new DataView(memory.buffer, reply, 8)
    const output = new Uint8Array(memory.buffer, result.getUint32(0, true), result.getUint32(4, true)).slice()
    teyraPost0(reply)
    return output
  }
  for (const points of [
    [], [0, 127, 128, 2047, 2048], [0xd7ff, 0xe000, 0xfeff, 0xffff, 0x10000, 0x10ffff]
  ]) {
    const bytes = new TextEncoder().encode(String.fromCodePoint(...points))
    assert.deepEqual(echo(bytes), bytes)
  }
  for (const bytes of [
    [0x80], [0xc0, 0x80], [0xc2], [0xe0, 0x80, 0x80], [0xed, 0xa0, 0x80],
    [0xe1, 0x41, 0x80], [0xf0, 0x80, 0x80, 0x80], [0xf0, 0x9f, 0xaa],
    [0xf4, 0x90, 0x80, 0x80], [0xf5, 0x80, 0x80, 0x80]
  ]) assert.throws(() => echo(bytes), WebAssembly.RuntimeError)
  assert.throws(() => teyraGuest1(), WebAssembly.RuntimeError)
})

guestBackends('a parked guest reader does not pin every subsequent short-lived transfer', guest, (t, backend) => {
  const { write, generate, invoke, fail } = project(t, backend)
  write('world.wit', `package tests:overlap;
world service {
    export release: func(events: stream<string>);
    export probe: async func() -> u32;
    export duplicate: async func() -> u32;
}`)
  write('main.te', `import { WitStream, WitStreamWrite } from "./api";
import { repeat } from "std/text";
import { clone } from "std/memory";
export fn release(events: WitStream) { events.release(); }
export async fn duplicate(): u32 {
    let events = WitStream.pipe();
    const reader = events.takeReader();
    const writer = events.takeWriter();
    writer.close();
    const pending = reader.readAsync();
    const first = await clone(pending);
    const second = await pending;
    first.release();
    second.release();
    return u32(0);
}
export async fn probe(): u32 {
    let parked = WitStream.pipe();
    const reader = parked.takeReader();
    const writer = parked.takeWriter();
    const pending = reader.readAsync();
    const block = repeat("a🪐b", 512);
    let sent = u32(0);
    for (let i = 0; i < 40; i += 1) {
        let channel = WitStream.pipe();
        const tx = channel.takeWriter();
        const rx = channel.takeReader();
        rx.release();
        const result = await tx.writeAsync(clone(block));
        match result.close() {
            WitStreamWrite.Closed => { sent += 1; },
            _ => { return u32(0); }
        }
    }
    if !pending.cancel() { return u32(0); }
    writer.close();
    return sent;
}`)
  generate()
  // In aggregate 160 KiB exceeds the 128 KiB guest arena.
  assert.equal(invoke('api', 'probe()'), '40')
  // A second await may inspect the cached status, but the ticket is single-use.
  fail(/unreachable|trap/i, 'component', 'run', 'api.wasm', '--invoke', 'duplicate()')
})

guestBackends('overlapping guests release nested host allocations while a dynamic reader is parked', guest, (t, backend) => {
  const { write, generate, component, invoke } = project(t, backend)
  const signature = ': async func(index: u32) -> result<list<string>, string>;'
  write('world.wit', 'package tests:batch; world source { export batch' + signature +
    ' export delayed' + signature + ' }')
  write('source.te', `import { repeat } from "std/text";
async fn turn(n: int): int => n + 1;
export async fn delayed(index: u32): Result<string[], string> {
    if index % 2 == 0 {
        let n = 0;
        while n < 32 { n = await turn(n); }
    }
    return batch(index);
}
export fn batch(index: u32): Result<string[], string> {
    if index % 2 == 0 { return Err(repeat("🪐x", 720)); }
    return Ok([repeat("a🪐b", 256), repeat("界", 1024)]);
}`)
  generate('provider', './source')
  write('world.wit', 'package tests:overlap; world service { import batch' + signature +
    ' import delayed' + signature +
    ' export drop: func(s: stream<list<string>>); export verify: async func(wait: bool) -> u32; }')
  write('main.te', `import { WitStream, batchAsync, delayedAsync } from "./api";
export fn drop(s: WitStream) { s.release(); }
async fn tick(): u32 => u32(1);
export async fn verify(wait: bool): u32 {
    let queued = WitStream.pipe();
    const reader = queued.takeReader();
    const writer = queued.takeWriter();
    const blocked = reader.readAsync();
    let total = u32(0);
    const count = wait ? 24 : 40;
    for (let i = 0; i < count; i += 1) {
        if wait && i % 4 == 0 {
            const firstCancel = delayedAsync(u32(2));
            const secondCancel = delayedAsync(u32(3));
            const _ = await tick();
            if !secondCancel.cancel() || !firstCancel.cancel() { return u32(0); }
        }
        const a = wait ? delayedAsync(u32(i)) : batchAsync(u32(i));
        const b = wait ? delayedAsync(u32(i + 1)) : batchAsync(u32(i + 1));
        const second = await b;
        const first = await a;
        for (const item of [first, second]) {
            match &item {
                Ok(values) => {
                    if values.length != 2 || values[0].length != 1024 || values[1].length != 1024 {
                        return u32(0);
                    }
                    total += 1;
                },
                Err(message) => {
                    if message.length != 2160 { return u32(0); }
                    total += 2;
                }
            }
        }
    }
    if !blocked.cancel() { return u32(0); }
    writer.close();
    return total;
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  // Each request exceeds the 128 KiB arena in aggregate and stays under
  // the default CLI fuel limit, including cancellation and callback turns.
  assert.equal(invoke('linked', 'verify(false)'), '120')
  assert.equal(invoke('linked', 'verify(true)'), '72')
})

guestBackends('cancelling an unpolled import releases nested owned parameters', guest, (t, backend) => {
  const { write, generate, invoke, component } = project(t, backend)
  const signature = 'consume: async func(items: list<stream<u8>>, extra: option<stream<u8>>);'
  write('world.wit', 'package tests:callee; world endpoint { export ' + signature + ' }')
  write('service.te', `import { WitStream, WitOption } from "./provider";
export fn consume(items: WitStream[], extra: WitOption) { panic("unexpected import"); }`)
  generate('provider', './service')
  write('world.wit', 'package tests:caller; world caller { import ' + signature +
    ' export probe: async func() -> u32; }')
  write('main.te', `import { WitStream, WitStreamWrite, WitOption, consumeAsync } from "./api";
export async fn probe(): u32 {
    let left = WitStream.pipe();
    let right = WitStream.pipe();
    const first = left.takeReader();
    const second = right.takeReader();
    const prepared = consumeAsync([first], WitOption.Some(second));
    if !prepared.cancel() || prepared.cancel() { return u32(0); }
    const a = left.takeWriter();
    const b = right.takeWriter();
    const firstStatus = a.tryWrite(u8(42));
    const secondStatus = b.tryWrite(u8(42));
    a.close();
    b.close();
    const x = match firstStatus { WitStreamWrite.Closed => 1, _ => 0 };
    const y = match secondStatus { WitStreamWrite.Closed => 1, _ => 0 };
    return u32(x + y);
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  assert.equal(invoke('linked', 'probe()'), '2')
})

guestBackends('a pure async guest yields to its caller and accepts cancellation between turns', guest, (t, backend) => {
  const { write, generate, component, invoke } = project(t, backend)
  write('world.wit', `package tests:turns;
world service {
    export many: async func() -> u32;
    export count: func() -> u32;
}`)
  write('service.te', `import { Context } from "std/context";
import { read, write, share } from "std/memory";

fn counter(): Shared<u32> {
    const key = Context<Shared<u32>>.typed();
    if !key.has() { key.initDefault(share(u32(0)), () => {}); }
    return key.require();
}

async fn tick(n: u32): u32 => n + 1;
export async fn many(): u32 {
    defer { write(counter(), value => { value += 1; }); }
    let n = u32(0);
    while n < 1024 { n = await tick(n); }
    return n;
}
export fn count(): u32 => read(counter(), n => n);`)
  generate('provider', './service')
  write('world.wit', `package tests:driver;
world app {
    import many: async func() -> u32;
    import count: func() -> u32;
    export probe: async func() -> u32;
}`)
  write('main.te', `import { manyAsync, count } from "./api";
async fn step(): u32 => u32(1);
export async fn probe(): u32 {
    const task = manyAsync();
    const _ = await step();
    if !task.cancel() || task.cancel() { return u32(0); }
    return count();
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  assert.equal(invoke('linked', 'probe()'), '1')
})

guestBackends('late subtask cancellation releases a returned reader before the caller resumes', guest, (t, backend) => {
  const { write, generate, component, invoke, fail } = project(t, backend)
  write('world.wit', `package tests:late;
world service {
    export fresh: async func() -> stream<u8>;
    export state: func() -> u32;
}`)
  write('service.te', `import { WitStream, WitStreamWriter, WitStreamWrite } from "./provider";
import { Context } from "std/context";

async fn tick(n: u32): u32 => n + 1;
export async fn fresh(): WitStream {
    let n = u32(0);
    while n < 17 { n = await tick(n); }
    let pair = WitStream.pipe();
    Context<WitStreamWriter>.typed().initDefault(pair.takeWriter(), () => {});
    return pair.takeReader();
}
export fn state(): u32 {
    const key = Context<WitStreamWriter>.typed();
    if !key.has() { return u32(0); }
    const writer = key.require();
    key.clearDefault();
    const status = writer.tryWrite(u8(9));
    writer.close();
    return match status { WitStreamWrite.Closed => u32(1), _ => u32(2) };
}`)
  generate('provider', './service')
  write('world.wit', `package tests:driver;
world app {
    import fresh: async func() -> stream<u8>;
    import state: func() -> u32;
    export probe: async func(turns: u32) -> u32;
    export abandon: async func() -> bool;
    export forward: async func() -> stream<u8>;
    export duplicate: async func();
    export keep: async func();
    export finish: func() -> u32;
    export observe: func() -> u32;
    export close-batch: func(batch: stream<stream<u8>>);
    export retry: async func() -> u32;
}`)
  write('main.te', `import { WitStream, WitStream2, WitStream2Write, freshAsync, state } from "./api";
import { clone } from "std/memory";
import { Context } from "std/context";
async fn step(n: u32): u32 => n + 1;
export fn observe(): u32 => state();
export fn closeBatch(batch: WitStream2) { batch.release(); }
export async fn retry(): u32 {
    const reader = await freshAsync();
    let pair = WitStream2.pipe();
    const writer = pair.takeWriter();
    closeBatch(pair.takeReader());
    const reply = writer.tryWrite(reader);
    writer.close();
    match reply {
        WitStream2Write.Closed(item) => { item.release(); },
        _ => { return u32(0); }
    }
    return state();
}
export async fn forward(): WitStream => await freshAsync();
export async fn duplicate(): void {
    const task = freshAsync();
    const first = await clone(task);
    first.release();
    const stale = await task;
    stale.release();
}
export async fn keep(): void {
    const reader = await freshAsync();
    Context<WitStream>.typed().initDefault(reader, () => {});
}
export fn finish(): u32 {
    const key = Context<WitStream>.typed();
    const reader = key.require();
    key.clearDefault();
    reader.release();
    return state();
}
export async fn abandon(): bool {
    const task = freshAsync();
    let turns = u32(0);
    while turns < 80 { turns = await step(turns); }
    return !task.cancel();
}
export async fn probe(turns: u32): u32 {
    const task = freshAsync();
    let n = u32(0);
    while n < turns { n = await step(n); }
    if task.cancel() { return state(); }
    const item = await task;
    item.release();
    return state() + 10;
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  // Include each scheduling window without pinning the exact turn at
  // which the cooperative scheduler delivers a subtask completion.
  const phases = new Set()
  for (const n of [1, 8, 14, 15, 16, 17, 20, 24, 30, 31, 32, 48, 80]) {
    const status = invoke('linked', 'probe(' + n + ')')
    assert.ok(['0', '1', '11'].includes(status), 'reader still open at turn ' + n + ': ' + status)
    phases.add(status)
  }
  // No reader created, returned reader discarded, reader explicitly consumed.
  assert.deepEqual(phases, new Set(['0', '1', '11']))
  assert.equal(invoke('linked', 'retry()'), '1')
  fail(/unreachable|trap/i, 'component', 'run', 'linked.wasm', '--invoke', 'duplicate()')

  // Inspect the same writer after the invocation ends. The import has
  // completed, but the guest never took the reader from the future.
  write('world.wit', `package tests:observer;
world observer {
    import abandon: async func() -> bool;
    import forward: async func() -> stream<u8>;
    import keep: async func();
    import finish: func() -> u32;
    import observe: func() -> u32;
    export check: async func() -> u32;
}`)
  write('observer.te', `import { abandonAsync, forwardAsync, keepAsync, finish, observe } from "./checker";
export async fn check(): u32 {
    if !(await abandonAsync()) { return u32(0); }
    const unused = observe();
    const reader = await forwardAsync();
    reader.release();
    const forwarded = observe();
    await keepAsync();
    return unused * 100 + forwarded * 10 + finish();
}`)
  generate('checker', './observer')
  component('plug', 'checker.wasm', '--plug', 'linked.wasm', '-o', 'observed.wasm')
  assert.equal(invoke('observed', 'check()'), '111')
})

guestBackends('async imports drop only unclaimed nested resource results', guest, (t, backend) => {
  const { write, generate, component, invoke } = project(t, backend)
  write('world.wit', `package tests:owners;
interface tickets {
    resource ticket;
    record batch { values: list<ticket> }
    issue: async func() -> result<batch, u32>;
    read: func(item: borrow<ticket>) -> u32;
    spent: func() -> u32;
}
world service { export tickets; }
world driver {
    import tickets;
    export use-one: async func() -> u32;
    export spent: func() -> u32;
}
world observer {
    import use-one: async func() -> u32;
    import spent: func() -> u32;
    export check: async func() -> u32;
}`)
  write('service.te', `import { Batch, Ticket, BorrowedTicket } from "./provider";
import { Context } from "std/context";
import { read, share, write } from "std/memory";
export async fn ticketsIssue(): Result<Batch, u32> {
    Context<Shared<u32>>.typed().initDefault(share(u32(0)), () => {});
    return Ok(new Batch { values: [
        Ticket.fromRepresentation(1), Ticket.fromRepresentation(2), Ticket.fromRepresentation(4)
    ] });
}
export fn ticketsRead(item: BorrowedTicket): u32 => item.representation();
export fn ticketsSpent(): u32 => read(Context<Shared<u32>>.typed().require(), n => n);
export fn destroyTicket(representation: u32) {
    write(Context<Shared<u32>>.typed().require(), n => { n += representation; });
}`)
  write('main.te', `import { ticketsIssueAsync, ticketsRead, ticketsSpent } from "./api";
import { clone } from "std/memory";
export async fn useOne(): u32 {
    const batch = match await ticketsIssueAsync() { Ok(value) => value, Err(_) => { return u32(0); } };
    const left = clone(batch.values[0]);
    const right = clone(batch.values[2]);
    left.release();
    const value = ticketsRead(right.borrow());
    right.release();
    return value * 10 + ticketsSpent();
}
export fn spent(): u32 => ticketsSpent();`)
  write('observer.te', `import { useOneAsync, spent } from "./checker";
export async fn check(): u32 {
    const before = await useOneAsync();
    return before * 10 + spent();
}`)
  generate('provider', './service', '--world', 'service')
  generate('api', './main', '--world', 'driver')
  generate('checker', './observer', '--world', 'observer')
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  component('plug', 'checker.wasm', '--plug', 'linked.wasm', '-o', 'observed.wasm')
  // The last owner moved into slot zero after the first was released.
  // Only the middle resource remains for automatic cleanup.
  assert.equal(invoke('observed', 'check()'), '457')
})

guestBackends('nested stream handles transfer once across cancellation races', guest, (t, backend) => {
  const { write, generate, invoke, component } = project(t, backend)
  // Wasmtime transfers non-numeric payloads between separate components.
  // Keep the peer's copy live until we test the losing cancellation.
  const operations = [
    'accept: func(input: stream<list<stream<u8>>>) -> u32;',
    'release-item: func();',
    'produce: func() -> stream<list<stream<u8>>>;',
    'deliver: func() -> u32;',
    'closed: func() -> u32;',
  ]
  write('world.wit', `package tests:peer;
world peer {
    export ignore: func(item: stream<u8>);
    ${operations.map(op => 'export ' + op).join('\n    ')}
}`)
  write('peer.te', `import {
    WitStream, WitStreamWriter, WitStreamWrite,
    WitStream2, WitStream2Writer, WitStream2Read, WitStream2Write
} from "./provider";
import { Context } from "std/context";
import { clone } from "std/memory";

export fn ignore(item: WitStream) { item.release(); }
export fn accept(input: WitStream2): u32 {
    const result = input.poll();
    input.release();
    return match result {
        WitStream2Read.Value(items) => {
            Context<WitStream>.typed().initDefault(clone(items[0]), () => {});
            u32(1)
        },
        _ => u32(0)
    };
}
export fn releaseItem() {
    const slot = Context<WitStream>.typed();
    const reader = slot.require();
    slot.clearDefault();
    reader.release();
}
export fn produce(): WitStream2 {
    let batch = WitStream2.pipe();
    Context<WitStream2Writer>.typed().initDefault(batch.takeWriter(), () => {});
    return batch.takeReader();
}
export fn deliver(): u32 {
    const slot = Context<WitStream2Writer>.typed();
    const writer = slot.require();
    slot.clearDefault();
    let payload = WitStream.pipe();
    Context<WitStreamWriter>.typed().initDefault(payload.takeWriter(), () => {});
    const item = payload.takeReader();
    const status = writer.tryWrite([item]);
    writer.close();
    return match status { WitStream2Write.Sent => u32(1), _ => u32(0) };
}
export fn closed(): u32 {
    const slot = Context<WitStreamWriter>.typed();
    const writer = slot.require();
    slot.clearDefault();
    const status = writer.tryWrite(u8(9));
    writer.close();
    return match status { WitStreamWrite.Closed => u32(1), _ => u32(0) };
}`)
  generate('provider', './peer')
  write('world.wit', `package tests:transfers;
world service {
    ${operations.map(op => 'import ' + op).join('\n    ')}
    export release: func(item: stream<u8>, batch: stream<list<stream<u8>>>);
    export probe: async func(mode: u32) -> u32;
}`)
  write('main.te', `import {
    WitStream, WitStream2, WitStreamWrite, WitStream2Read, WitStream2Write,
    accept, releaseItem, produce, deliver, closed
} from "./api";
import { clone } from "std/memory";
export fn release(item: WitStream, batch: WitStream2) {
    item.release();
    batch.release();
}
async fn step(): u32 => u32(1);

export async fn probe(mode: u32): u32 {
    if mode == 3 || mode == 4 {
        const input = produce();
        const reading = input.readAsync();
        const _ = await step();
        if deliver() != 1 { return u32(10); }
        if mode == 3 {
            if !reading.cancel() { return u32(11); }
        } else {
            const received = await reading;
            match received.release() {
                WitStream2Read.Value(items) => { const accepted = clone(items[0]); accepted.release(); },
                WitStream2Read.Last(items) => { const accepted = clone(items[0]); accepted.release(); },
                _ => { return u32(16); }
            }
        }
        return closed();
    }
    let payload = WitStream.pipe();
    let batch = WitStream2.pipe();
    const item = payload.takeReader();
    const writer = payload.takeWriter();
    const tx = batch.takeWriter();
    const rx = batch.takeReader();
    const writing = tx.writeAsync([item]);
    if mode != 0 { const _ = await step(); }
    if mode == 2 || mode == 5 {
        if accept(rx) != 1 { return u32(14); }
        if mode == 2 {
            if !writing.cancel() { return u32(12); }
        } else {
            const sent = await writing;
            match sent.close() {
                WitStream2Write.Sent => {},
                WitStream2Write.Last => {},
                _ => { return u32(17); }
            }
        }
        match writer.tryWrite(u8(9)) {
            WitStreamWrite.Pending => {},
            _ => { return u32(13); }
        }
        releaseItem();
    } else if mode == 6 {
        rx.release();
        const reply = await writing;
        match reply.close() {
            WitStream2Write.Closed(items) => { const retained = clone(items[0]); retained.release(); },
            _ => { return u32(18); }
        }
    } else {
        if !writing.cancel() { return u32(15); }
        rx.release();
    }
    const status = writer.tryWrite(u8(9));
    writer.close();
    return match status { WitStreamWrite.Closed => u32(1), _ => u32(0) };
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'provider.wasm', '-o', 'linked.wasm')
  // Before polling, parked, accepted write/read races, ordinary delivery,
  // and a closed peer returning an unsent owned item to the sender.
  for (let mode = 0; mode < 7; mode++) {
    assert.equal(invoke('linked', 'probe(' + mode + ')'), '1', 'transfer phase ' + mode)
  }
})

guestBackends('guests create, inspect and release error contexts through the canonical ABI', guest, (t, backend) => {
  const { write, generate, invoke } = project(t, backend)
  write('world.wit', `package bench:debug;
world service {
    export inspect: func(message: string) -> string;
    export expose: func(message: string) -> error-context;
    export release: func(reason: error-context);
}`)
  write('main.te', `import { WitErrorContext } from "./api";

export fn inspect(message: string): string {
    const context = WitErrorContext.make(message);
    const text = context.debugMessage();
    context.release();
    return text;
}

export fn expose(message: string): WitErrorContext => WitErrorContext.make(message);
export fn release(reason: WitErrorContext) { reason.release(); }`)
  generate()
  assert.equal(invoke('api', 'inspect("résumé 🪐")'), '"résumé 🪐"')
})

guestBackends('async guest handlers preserve records, errors and UTF-16 across await', guest, async (t, backend) => {
  const { write, generate, invoke, web, fail } = project(t, backend)
  write('world.wit', `package test:continuations;
interface model {
  record packet { text: string, steps: list<u32> }
}
world app {
  use model.{packet};
  export update: async func(input: packet) -> result<packet, string>;
  export echo: async func(s: string) -> string;
  export turns: async func(n: u32) -> u32;
  export blocked: async func() -> u32;
}`)
  write('main.te', `import { Packet } from "./api";
import { deferred } from "std/tasks";

async fn later<T>(value: T): T => value;

async fn validate(value: Packet): Result<Packet, string> {
    if value.steps.length == 0 { return Err(await later("empty 🪐")); }
    return Ok(await later(value));
}

export async fn update(input: Packet): Result<Packet, string> {
    let packet = (await validate(input))?;
    packet.steps.push(u32(packet.text.length));
    return Ok(packet);
}

export async fn echo(s: string): string {
    const part = await later(s);
    return part + (await later("!"));
}

export async fn turns(n: u32): u32 {
    let total = u32(0);
    while total < n { total = await later(total + 1); }
    return total;
}

export async fn blocked(): u32 => await deferred<u32>().future();`)
  generate()
  assert.equal(invoke('api', 'update({text: "界🪐", steps: [4, 5]})'), 'ok({text: "界🪐", steps: [4, 5, 3]})')
  assert.equal(invoke('api', 'update({text: "x", steps: []})'), 'err("empty 🪐")')
  assert.equal(invoke('api', 'turns(128)'), '128')
  fail(/unreachable|trap/i, 'component', 'run', 'api.wasm', '--invoke', 'blocked()')
  const api = await web('api')
  assert.equal(await api.turns(128), 128)
  for (let i = 0; i < 128; i++) assert.equal(await api.echo('Ю🪐' + i), 'Ю🪐' + i + '!')
})

guestBackends('bare Wasm evaluates scalar arguments and owned field defaults without leaking', {}, (t, backend) => {
  const { write, core } = project(t, backend)
  write('defaults.te', `fn amount(a:i32,b:i32=10,c:i32=3):i32=>a+b*c;
export native fn total(a:i32):i32=>amount(a);
fn read(n:&i32):i32=>n;
fn accept(n:&move i32):i32=>n;
export native fn test(n:i32):i32=>accept(read(n));

struct Person {
    name: string = "Guest";
    score: i32 = 3;
}

export native fn defaults(): i32 {
    const person = new Person {};
    return i32(person.name.length) * person.score;
}`)
  const { total, test, defaults, memory } = core('defaults')
  assert.equal(total(12), 42)
  assert.equal(test(42), 42)
  assert.equal(defaults(), 15)
  const before = memory.buffer.byteLength
  for (let i = 0; i < 32768; i++) assert.equal(defaults(), 15)
  assert.equal(memory.buffer.byteLength, before)
})

guestBackends('channel copies release scratch storage on cancellation and observe a dropped peer', guest, (t, backend) => {
  const { write, generate, invoke } = project(t, backend)
  write('world.wit', `package test:signals;
world actions {
    export packets: func(s: stream<u32>) -> stream<u32>;
    export answer: func(f: future<string>) -> future<string>;
    export no-value: func(s: stream, f: future);
    export input: func(s: stream<u32>, f: future<string>) -> string;
    export verify: func() -> u32;
}`)
  write('main.te', `import { WitStream, WitStreamRead, WitFuture, WitFutureRead, WitStream2, WitFuture2, WitStreamWrite, WitFutureWrite } from "./api";

export fn packets(s: WitStream): WitStream => s;
export fn answer(f: WitFuture): WitFuture => f;
export fn noValue(s: WitStream2, f: WitFuture2) {
    s.release();
    f.release();
}

export fn input(s: WitStream, f: WitFuture): string {
    s.release();
    const read = f.poll();
    f.release();
    return match read {
        WitFutureRead.Value(value) => value,
        _ => ""
    };
}

export fn verify(): u32 {
    let stream = WitStream.pipe();
    const sr = stream.takeReader();
    const sw = stream.takeWriter();
    for (let i = 0; i < 256; i += 1) {
        match sr.poll() {
            WitStreamRead.Pending => {},
            _ => { return u32(1); }
        }
        match sw.tryWrite(7) {
            WitStreamWrite.Pending => {},
            _ => { return u32(2); }
        }
    }
    sw.close();
    match sr.poll() {
        WitStreamRead.Closed => {},
        _ => { return u32(3); }
    }
    sr.release();
    let future = WitFuture.pipe();
    const fr = future.takeReader();
    const fw = future.takeWriter();
    match fr.poll() {
        WitFutureRead.Pending => {},
        _ => { return u32(4); }
    }
    fr.release();
    match fw.tryWrite("😀") {
        WitFutureWrite.Closed => {},
        _ => { return u32(5); }
    }
    fw.close();
    return u32(42);
}`)
  generate()
  assert.equal(invoke('api', 'verify()'), '42')
})

guestBackends('a Teyra guest reads transferred records from a stream and a future and acknowledges both', guest, (t, backend) => {
  const { cwd, write, generate, invoke, component } = project(t, backend)
  compileFixture(cwd, 'packets.wat', 'sender.wasm')
  write('world.wit', `package bench:channels;
world reader {
    import events: interface {
        record packet { id: u32, name: string }
        packets: func() -> stream<packet>;
        next: func() -> future<packet>;
    }
    import ack-stream: func() -> u32;
    import ack-future: func() -> u32;
    import send: func(at:u32) -> u32;
    import end: func();
    import resolve: func() -> u32;
    import finish: func();
    export verify: func() -> string;
}`)
  write('main.te', `import { WitStreamRead, WitFutureRead, eventsPackets, eventsNext, ackStream, ackFuture, send, end, resolve, finish } from "./api";

export fn verify(): string {
    const events = eventsPackets();
    const task = eventsNext();
    let output = "";
    const wait = send(16);
    if wait != 4294967295 { return "immediate"; }
    match events.poll() {
        WitStreamRead.Value(packet) => { if packet.id == 42 { output = packet.name; } },
        _ => { return "expected stream"; }
    }
    if ackStream() != 16 { return "missing stream ack"; }
    end();
    events.release();
    const waiting = resolve();
    if waiting != 4294967295 { return "resolved early"; }
    match task.poll() {
        WitFutureRead.Value(reply) => { output = output + reply.name; },
        _ => { return "expected future"; }
    }
    if ackFuture() != 0 { return "missing future ack"; }
    finish();
    task.release();
    return output;
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'sender.wasm', '-o', 'composed.wasm')
  assert.equal(invoke('composed', 'verify()'), '"hello 🪐hello 🪐"')
})

guestBackends('a Teyra producer hands both readers to another component and completes the waiting copies', guest, (t, backend) => {
  const { cwd, write, generate, invoke, component } = project(t, backend)
  compileFixture(cwd, 'channel-reader.wat', 'reader.wasm')
  write('world.wit', `package bench:channels;
world sender {
    import listen: func(events: stream<u32>, answer: future<u32>);
    import finish: func() -> u32;
    export verify: func() -> u32;
}`)
  write('main.te', `import { WitStream, WitStreamWrite, WitFuture, WitFutureWrite, listen, finish } from "./api";

export fn verify(): u32 {
    let events = WitStream.pipe();
    let answer = WitFuture.pipe();
    const stream = events.takeWriter();
    const future = answer.takeWriter();
    listen(events.takeReader(), answer.takeReader());
    match stream.tryWrite(17) {
        WitStreamWrite.Sent => {},
        _ => { return u32(1); }
    }
    match future.tryWrite(25) {
        WitFutureWrite.Sent => {},
        _ => { return u32(2); }
    }
    const result = finish();
    stream.close();
    future.close();
    return result;
}`)
  generate()
  component('plug', 'api.wasm', '--plug', 'reader.wasm', '-o', 'composed.wasm')
  assert.equal(invoke('composed', 'verify()'), '42')
})

guestBackends('task.return supports an empty result, a joined sum, multiple lanes and an indirect record', guest, (t, backend) => {
  const { write, generate, invoke } = project(t, backend)
  write('world.wit', `package bench:indirect;
interface records {
    record big { n0: u32, n1: u32, n2: u32, n3: u32, n4: u32, n5: u32, n6: u32, n7: u32, n8: u32, n9: u32, n10: u32, n11: u32, n12: u32, n13: u32, n14: u32, n15: u32, n16: u32, n17: u32 }
}
world app {
    use records.{big};
    export large: async func(recorded: big) -> big;
    export say: async func();
    export word: async func(a: string) -> result<string,u64>;
    export pair: async func(n: u32) -> tuple<u32, s32, f64, string>;
}`)
  write('main.te', `import { Big, WitTuple } from "./api";
export fn large(recorded: Big): Big => recorded;
export fn say() {}
export fn word(a: string): Result<string,u64> => Ok(a);
export fn pair(n: u32): WitTuple => new WitTuple { item0: n, item1: -7, item2: 4.25, item3: "Ю" };`)
  generate()
  const record = '{' + Array.from({ length: 18 }, (_, i) => `n${i}: ${i}`).join(', ') + '}'
  assert.equal(invoke('api', 'say()'), '()')
  assert.equal(invoke('api', 'word("Ю🪐")'), 'ok("Ю🪐")')
  assert.equal(invoke('api', 'pair(42)'), '(42, -7, 4.25, "Ю")')
  assert.equal(invoke('api', `large(${record})`), record)
})
