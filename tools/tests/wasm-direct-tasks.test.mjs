import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['direct', 'llvm']

function compile(t, backend, name, options) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra guest continuations '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  if (name === 'pressure') {
    // The prefix creates far more local temporaries than the private heap
    // can hold for 256 parked frames. Only the sum and Future cross await.
    const prefix = Array.from({ length: 512 }, (_, i) =>
      '    const step' + i + ' = value + 1; value = step' + i + ';').join('\n')
    writeFileSync(join(cwd, 'main.te'), `
import { Future, Poll, deferred, runReady, hasPendingTasks } from "std/tasks";
async fn park(gate: Future<int>, n: int): int {
    let value = n;
${prefix}
    return value + (await gate);
}
fn run(): int => match runReady(1024) {Ok(n) => n, Err(_) => -1};
export native fn pressure(): int {
    const gate = deferred<int>();
    let jobs: Future<int>[] = [];
    for (let i = 0; i < 256; i += 1) { jobs.push(park(gate.future(), i)); }
    if run() != 256 || run() != 0 || !gate.resolve(1) || run() != 256 || hasPendingTasks() {return -1;}
    let total = 0;
    for (let i = 0; i < jobs.length; i += 1) {
        match jobs[i].poll() { Poll.Ready(n) => {total += n;}, _ => {return -2;} }
    }
    return total;
}`)
  } else if (name === 'intervals') {
    // Each discarded Packet is dead before the next await. Extending
    // every temporary through the loop exceeds the activation budget.
    const steps = '            await packet(0);\n'.repeat(420)
    writeFileSync(join(cwd, 'main.te'), `
import { clone, read, share, write } from "std/memory";
import { Future, Poll, deferred, runReady, hasPendingTasks } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import native fn runtimeEnd(): void from "wasm/teyra.cabi" as "runtimeEnd";

struct Packet {
    label: string;
    values: int[];
}

async fn packet(n: int): Packet => new Packet { label: "ready", values: [n] };

async fn collect(gate: Future<int>, drops: Shared<int>, rebuild: bool): int {
    defer { write(drops, n => { n += 10; }); }
    let owner = new Packet { label: "start", values: [3] };
    const rounds = [0, 1];
    for (const round of rounds) {
        let left = 2;
        while left > 0 {
            defer { write(drops, n => { n += 1; }); }
            left -= 1;
            const expected = rebuild && round == 1 ? "ready!" : "ready";
            if left == 1 {
                owner = await packet(owner.values[0] + 1);
                if round == 1 {
                    if rebuild {
                        owner = new Packet {
                            label: owner.label + "!",
                            values: [owner.values[0] + (await clone(gate))]
                        };
                    } else {
                        owner.values[0] += await clone(gate);
                    }
                }
            } else {
                if owner.label != expected { return -1; }
                owner.label = "done";
                owner.values[0] += 1;
            }
${steps}
            if owner.label == expected { continue; }
            if round == 1 { return owner.values[0]; }
            break;
        }
    }
    return -7;
}

fn drive(): int => match runReady(4096) { Ok(n) => n, Err(_) => -1 };

export native fn exercise(cancel: bool, rebuild: bool): int {
    const drops = share(0);
    const gate = deferred<int>();
    const job = collect(gate.future(), clone(drops), rebuild);
    if drive() < 1 || drive() != 0 || read(drops, n => n) != 2 { return -2; }
    if cancel && !job.cancel() { return -3; }
    if !gate.resolve(35) || drive() < 0 || hasPendingTasks() { return -4; }
    if read(drops, n => n) != (cancel ? 13 : 14) { return -5; }
    return match job.poll() {
        Poll.Ready(value) => value,
        Poll.Cancelled => 0,
        Poll.Pending => -6
    };
}

export native fn live(): u64 => liveAllocationCount();
export native fn close() { unsafe runtimeEnd(); }
`)
  } else if (name === 'liveIntervals') {
    // All bindings are read after 512 suspensions in the same iteration.
    // These 512 x 512 intervals alone exhaust the activation budget.
    const names = Array.from({ length: 512 }, (_, i) => 'v' + i)
    writeFileSync(join(cwd, 'main.te'), `
import { runReady } from "std/tasks";
async fn step(n: int): int => n;
async fn collect(seed: int): int {
    let total = 0;
    for (let i = 0; i < 2; i += 1) {
${names.map((name, i) => '        const ' + name + ' = seed + i + ' + i + ';').join('\n')}
${'        await step(i);\n'.repeat(512)}
${names.map(name => '        total += ' + name + ';').join('\n')}
    }
    return total;
}
export native fn start(seed: int) {
    const _ = collect(seed);
    const _ = runReady(4096);
}
`)
  } else if (name === 'arguments') {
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
  return { result, cwd }
}

function build(t, backend, name, options = [], trace = null) {
  const { result, cwd } = compile(t, backend, name, options)
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (process.env.WASM_TOOLS) {
    const mvp = options.includes('none') ? ['--features=mvp'] : []
    execFileSync(process.env.WASM_TOOLS, ['validate', ...mvp, 'guest.wasm'], { cwd })
  }
  const module = new WebAssembly.Module(readFileSync(join(cwd, 'guest.wasm')))
  if (trace) {
    assert.deepEqual(WebAssembly.Module.imports(module), [{ module: 'probe', name: 'record', kind: 'function' }])
    return new WebAssembly.Instance(module, { probe: { record: n => trace.push(n) } }).exports
  }
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  return new WebAssembly.Instance(module).exports
}

for (const backend of backends) {
  for (const mvp of [true, false]) {
    test(backend + ' finalizes one core instance after its last call ' + (mvp ? 'MVP' : 'default'), t => {
      const events = []
      const options = mvp ? ['--wasm-features', 'none', '--memory-check'] : []
      const e = build(t, backend, 'shutdown', options, events)
      assert.equal(e.setup(), 42)
      assert.equal(e.pending(), 1)
      assert.deepEqual(events, [])
      e.close()
      assert.deepEqual(events, [1, 7, 11])
      assert.throws(() => e.close(), WebAssembly.RuntimeError)
      assert.deepEqual(events, [1, 7, 11])
    })
  }

  test(backend + ' rejects finalization inside a live context', t => {
    const events = []
    const e = build(t, backend, 'shutdown', [], events)
    assert.equal(e.setup(), 42)
    assert.throws(() => e.inside(), WebAssembly.RuntimeError)
    assert.deepEqual(events, [])
  })
}

function repeat(e, check) {
  check()
  const size = e.memory.buffer.byteLength
  for (let i = 0; i < 1000; i++) check()
  assert.equal(e.memory.buffer.byteLength, size)
}

// The same arguments and expected results drive all three code generators.
// Keep the native run on the LLVM lane so the direct lane works without clang.
const exclusiveCases = [
  ['stored', [5], 10],
  ['stored', [-9], -4],
  ['projected', [], 8],
  ['suspend', [false], 42],
  ['suspend', [true], 0],
  ['loop', [], 29],
  ['pattern', [], 44],
  ['wholeCapture', [], 42]
]

if (backends.includes('llvm')) {
  test('native exclusive captures preserve caller storage and release every allocation', t => {
    const cwd = mkdtempSync(join(tmpdir(), 'teyra native captures '))
    t.after(() => rmSync(cwd, { recursive: true, force: true }))
    const source = new URL('../../compiler/tests/fixtures/wasm/guest_exclusive.te', import.meta.url)
    const checks = exclusiveCases.map(([name, args, expected]) => {
      const call = name + '(' + args.join(', ') + ')'
      return '        if ' + call + ' != ' + expected + ' { panic("' + call + '"); }'
    })
    writeFileSync(join(cwd, 'main.te'), readFileSync(source, 'utf8') + `
fn main() {
    for (let i = 0; i < 1001; i += 1) {
${checks.join('\n')}
    }
}`)
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
    const result = spawnSync(cli, ['run', 'main.te', '--memory-check'], { cwd, env, encoding: 'utf8', timeout: 120000 })
    assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  })
}

for (const backend of backends) {
  test(backend + ' dispatches inherited context in FIFO order and recovers after feedback limits', t => {
    const e = build(t, backend, 'dispatch', ['--wasm-features', 'none'])
    assert.equal(e.open(), 1)
    repeat(e, () => {
      for (let mode = 0; mode <= 2; mode++) {
        assert.equal(e.sequence(mode), 1)
        assert.equal(e.suspended(mode), 1)
      }
      assert.equal(e.synchronous(), 1)
    })
    assert.deepEqual([9999, 10000, 2].map(e.feedback), [0, 1, 0])
    assert.equal(e.close(), 1)
  })

  test(backend + ' dispatches asynchronous map values and reduces returned closures across cancellation', t => {
    const e = build(t, backend, 'routes', ['--wasm-features', 'none'])
    repeat(e, () => {
      assert.equal(e.run(0), 41)
      assert.equal(e.run(1), 1)
      assert.equal(e.run(2), 2)
    })
  })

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
      assert.equal(e.widths(), 697)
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
      assert.equal(e.settledBeforeDefer(), 5)
    })
    assert.equal(e.waiting(), 0)
    assert.equal(e.launch(), 1)
    assert.equal(e.waiting(), 1)
  })
}

for (const backend of backends) {
  test(backend + ' infers owned async results and keeps checked read captures live across suspension', t => {
    const e = build(t, backend, 'captures', ['--wasm-features', 'none'])
    repeat(e, () => {
      assert.equal(e.observe(), 42)
      assert.equal(e.implicit(), 42)
      assert.equal(e.suspended(false), 42)
      assert.equal(e.suspended(true), 0)
      assert.equal(e.dual(0), 0)
      assert.equal(e.dual(1), 42)
      assert.equal(e.dual(2), 42)
    })
  })

  test(backend + ' returns and forwards checked exclusive captures through calls, suspension and break', t => {
    const e = build(t, backend, 'exclusive', ['--wasm-features', 'none'])
    repeat(e, () => {
      for (const [name, args, expected] of exclusiveCases) {
        assert.equal(e[name](...args), expected, name + '(' + args.join(', ') + ')')
      }
    })
  })

  test(backend + ' dispatches checked witnesses and retires dynamic payloads after cancellation', t => {
    const e = build(t, backend, 'dynamic', ['--wasm-features', 'none'])
    repeat(e, () => {
      assert.equal(e.dispatch(false), 7)
      assert.equal(e.dispatch(true), 20)
      assert.equal(e.sizes(), 34)
      assert.equal(e.handles(), 42)
      assert.equal(e.retirement(true), 1)
      assert.equal(e.retirement(false), 42)
      assert.equal(e.mixed(false), 42)
      assert.equal(e.mixed(true), 0)
    })
  })

  test(backend + ' preserves 128-bit values through suspension, cancellation and formatting', t => {
    const e = build(t, backend, 'wide', ['--wasm-features', 'none'])
    repeat(e, () => assert.deepEqual([0, 1, 2].map(e.exercise), [0, 1, 2]))
    const values = [0n, 1n, -1n, 10n ** 32n, -123456789012345678901234567890n]
    for (const width of [32n, 63n, 64n, 95n, 96n, 127n, 128n]) {
      const bit = 1n << width
      values.push(bit - 1n, bit, bit + 1n, -bit)
    }
    for (const value of values) {
      const hi = BigInt.asIntN(64, value >> 64n)
      const lo = BigInt.asIntN(64, value)
      for (const [fn, convert] of [[e.decimal, BigInt.asIntN], [e.positive, BigInt.asUintN]]) {
        const text = String(convert(128, value))
        for (let i = 0; i < text.length; i++) {
          assert.equal(fn(hi, lo, i), text.charCodeAt(i))
        }
        assert.equal(fn(hi, lo, text.length), -1)
      }
    }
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

if (backends.includes('direct')) {
  test('direct retains the activation budget for values live through every await', t => {
    const { result } = compile(t, 'direct', 'liveIntervals', ['--wasm-features', 'none'])
    assert.equal(result.status, 1, result.error?.message ?? result.stdout + result.stderr)
    assert.match(result.stdout + result.stderr, /direct async activation exceeds the code budget/)
  })

  test('direct saves loop-carried values across many awaits and drops active owners on cancellation', t => {
    const e = build(t, 'direct', 'intervals', ['--wasm-features', 'none', '--memory-check'])
    assert.equal(e.exercise(false, false), 42)
    const live = e.live()
    for (const rebuild of [true, false]) {
      for (const cancel of [true, false, true]) {
        assert.equal(e.exercise(cancel, rebuild), cancel ? 0 : 42)
        assert.equal(e.live(), live)
      }
    }
    e.close()
  })

  test('direct keeps only live values in 256 simultaneous continuations', t => {
    const e = build(t, 'direct', 'pressure')
    assert.equal(e.pressure(), 256 * 513 + (255 * 256) / 2)
    const size = e.memory.buffer.byteLength
    assert.equal(e.pressure(), 256 * 513 + (255 * 256) / 2)
    assert.equal(e.memory.buffer.byteLength, size)
  })

  test('direct isolates incoming and returned canonical buffers from parked tasks', t => {
    const e = build(t, 'direct', 'transfer')
    const alloc = (size, alignment = 1) => e.cabi_realloc(0, 0, alignment, size)
    const view = () => new DataView(e.memory.buffer)
    const read = p => view().getUint32(p, true)
    const write = (p, n) => view().setUint32(p, n, true)
    function text(value) {
      const bytes = new TextEncoder().encode(value)
      const ptr = alloc(bytes.length)
      new Uint8Array(e.memory.buffer, ptr, bytes.length).set(bytes)
      return [ptr, bytes.length]
    }
    function unpack(p) {
      const bytes = new Uint8Array(e.memory.buffer, read(p), read(p + 4))
      return new TextDecoder('utf-8', { fatal: true }).decode(bytes)
    }
    const trap = fn => assert.throws(fn, WebAssembly.RuntimeError)
    repeat(e, () => {
      assert.equal(e.start(...text('🪐prefix')), 1)
      assert.equal(e.waiting(), 1)
      const bad = alloc(1)
      view().setUint8(bad, 0xff)
      trap(() => e.echo(bad, 1))
      trap(() => e.echo(bad, 1))
      trap(() => e.broken())
      const [ptr, n] = text('α')
      assert.equal(e.waiting(), 1)
      const grown = e.cabi_realloc(ptr, n, 1, n + 1)
      view().setUint8(grown + n, 98)
      const reply = e.echo(grown, n + 1)
      assert.equal(unpack(reply), 'αb!')
      trap(() => e.waiting())
      trap(() => e.cabi_realloc(0, 0, 1, 8))
      trap(() => e.cabi_post_finish(reply))
      e.cabi_post_echo(reply)
      trap(() => e.cabi_post_echo(reply))
      const array = alloc(16, 4)
      const values = ['🐙', 'β']
      for (let i = 0; i < values.length; i++) {
        const [p, size] = text(values[i])
        write(array + 8 * i, p)
        write(array + 8 * i + 4, size)
      }
      const items = e.items(array, 2)
      assert.equal(read(items + 4), 2)
      assert.deepEqual([unpack(read(items)), unpack(read(items) + 8)], values)
      e.cabi_post_items(items)
      const result = e.finish(...text('尾'))
      assert.equal(unpack(result), '🪐prefix|尾')
      e.cabi_post_finish(result)
      assert.equal(e.waiting(), 0)
    })
  })
}
