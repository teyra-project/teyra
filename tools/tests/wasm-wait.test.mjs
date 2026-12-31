import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { copyFileSync, mkdtempSync, realpathSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const cli = process.env.TEYRA || 'teyra'
const tools = process.env.WASM_TOOLS || 'wasm-tools'
const provider = process.env.TEYRA_WASM_PROVIDER

function checkTaskModule() {
  const assert = require('node:assert/strict')
  function instance(file) {
    const module = new WebAssembly.Module(require('node:fs').readFileSync(file))
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    return new WebAssembly.Instance(module).exports
  }
  const tasks = instance(process.argv[1])
  const loans = instance(process.argv[2])
  const channels = instance(process.argv[3])
  function check() {
    assert.equal(tasks.exercise(2), 2)
    assert.equal(tasks.exercise(1), 3)
    assert.equal(tasks.exercise(-7), -7)
    assert.equal(tasks.exercise(0), 0)
    assert.equal(tasks.steps(), 3)
    assert.equal(tasks.fanout(), 213)
    assert.equal(tasks.groupCancel(), 22)
    assert.equal(loans.scoped(5), 24)
    assert.equal(loans.scoped(0), 0)
    assert.equal(channels.fifo(), 123456)
    assert.equal(channels.cancelReceivers(), 1)
    assert.equal(channels.selection(), 17)
    assert.equal(channels.variants(), 42)
    assert.equal(channels.bounded(), 42)
    assert.equal(channels.timers(), 42)
  }
  check()
  const size = tasks.memory.buffer.byteLength
  const loanSize = loans.memory.buffer.byteLength
  const channelSize = channels.memory.buffer.byteLength
  for (let i = 0; i < 1000; i++) check()
  assert.equal(tasks.memory.buffer.byteLength, size)
  assert.equal(loans.memory.buffer.byteLength, loanSize)
  assert.equal(channels.memory.buffer.byteLength, channelSize)
}

test('LLVM wasm32 tasks park, wake and release owned coroutine frames without host imports', t => {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'teyra guest tasks ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const modules = ['tasks', 'loans', 'channels']
  for (const name of modules) {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_' + name + '.te', import.meta.url)
    copyFileSync(fixture, join(cwd, name + '.te'))
  }
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  for (const flags of [['--prod'], ['--wasm-opt', '0']]) {
    const file = flags[0] === '--prod' ? 'release.wasm' : 'debug.wasm'
    for (const name of modules) {
      const build = spawnSync(cli, ['build', name + '.te', '--target', 'wasm32-unknown-unknown',
        '--lib', ...flags, '-o', name + file], { cwd, env, encoding: 'utf8', timeout: 120000 })
      assert.equal(build.status, 0, build.error?.message ?? build.stdout + build.stderr)
    }
    // An accidental spin on an empty queue must fail the test deterministically.
    const run = spawnSync(process.execPath, ['--input-type=commonjs', '-e', '(' + checkTaskModule + ')()', ...modules.map(name => name + file)],
      { cwd, env, encoding: 'utf8', timeout: 30000 })
    assert.equal(run.status, 0, run.error?.message ?? run.stdout + run.stderr)
  }
})

test('guest waits for channel peers and a nested async import without reusing a suspended arena', {
  skip: (!process.env.TEYRA_WIT_BINDGEN || !provider) && 'set TEYRA_WIT_BINDGEN and TEYRA_WASM_PROVIDER',
}, t => {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'teyra wait ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const write = (name, source) => writeFileSync(join(cwd, name), source + '\n')
  const run = (command, ...args) => {
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
    if (args[0] === 'run') delete env.TEYRA_CLANG
    const p = spawnSync(command, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
    assert.equal(p.status, 0, p.error?.message ?? p.stdout + p.stderr)
  }
  for (const [fixture, name] of [['async', 'source'], ['wait-peer', 'peer'],
    ['wait-for-number', 'waiter'], ['wait-for-cancel', 'canceller']]) {
    const source = new URL('../../runtime/wasm-host/tests/' + fixture + '.wat', import.meta.url)
    run(tools, 'parse', fileURLToPath(source), '-o', name + '.wasm')
  }

  write('provider.wit', `package tests:cancel;
world provider {
    export park: async func(input: future<u32>) -> u32;
    export count: func() -> u32;
}`)
  write('service.te', `import { WitFuture } from "./provider";
import { Context } from "std/context";
import { read, write, share } from "std/memory";

fn counter(): Shared<u32> {
    const key = Context<Shared<u32>>.typed();
    if !key.has() { key.initDefault(share(u32(0)), () => {}); }
    return key.require();
}

export async fn park(input: WitFuture): u32 {
    defer { write(counter(), n => { n += 1; }); }
    const result = await input.readAsync();
    result.release();
    return u32(0);
}

export fn count(): u32 => read(counter(), n => n);`)
  run(cli, 'component', 'bindings', 'provider.wit', '--guest', './service', '-o', 'provider.te')
  run(cli, 'component', 'build', 'provider.te', '--wit', 'provider.wit', '--guest', '--prod', '-o', 'provider.wasm')

  write('world.wit', `package tests:pending;
world app {
    import double: async func(input: future<u32>) -> u32;
    import listen: async func(events: stream<u8>, answer: future<u32>);
    import park: async func(input: future<u32>) -> u32;
    import count: func() -> u32;
    export echo: async func(text: string) -> string;
    export ready: async func();
    export immediate: async func();
    export parallel: async func(input: future<u32>) -> u32;
    export abort: async func(input: future<u32>, trigger: stream<u8>) -> u32;
    export before-start: async func(input: future<u32>) -> u32;
    export queued-import: async func(first: future<u32>, second: future<u32>, trigger: stream<u8>) -> u32;
    export repeated: async func(input: future<u32>) -> u32;
    export cancel-read: async func(input: future<u32>, delay: u32) -> u32;
    export cancel-write: async func(delay: u32) -> u32;
    export exchange: async func() -> u32;
    export discard: async func(events: stream<u8>) -> u32;
    export receive: async func(events: stream<u8>, answer: future<u32>) -> u32;
    export send: async func(input: future<u32>) -> u32;
}`)
  write('main.te', `import {
    WitStream, WitFuture, WitStreamRead, WitFutureRead,
    WitStreamWrite, WitFutureWrite, doubleAsync, listenAsync, parkAsync, count
} from "./api";
import { deferred, hasPendingTasks } from "std/tasks";
import { clone } from "std/memory";

async fn suffix(value: string): string => value + "!";
async fn abandoned(): void { await deferred<int>().future(); }
export async fn echo(text: string): string {
    const parked = abandoned();
    return await suffix(text);
}

export async fn ready(): void {
    const _ = await suffix("ready");
}

export fn immediate(): void {
    if hasPendingTasks() { panic("a task escaped its WIT invocation"); }
}

export async fn abort(input: WitFuture, trigger: WitStream): u32 {
    const parked = parkAsync(input);
    const release = await trigger.readAsync();
    release.release();
    if !parked.cancel() || parked.cancel() { return u32(0); }
    return count();
}

export async fn beforeStart(input: WitFuture): u32 {
    const scheduled = parkAsync(input);
    if !scheduled.cancel() || scheduled.cancel() { return u32(0); }
    return count();
}

export async fn queuedImport(first: WitFuture, second: WitFuture, trigger: WitStream): u32 {
    const running = parkAsync(first);
    const waiting = parkAsync(second);
    const release = await trigger.readAsync();
    release.release();
    if !waiting.cancel() || !running.cancel() { return u32(0); }
    return count();
}

export async fn repeated(input: WitFuture): u32 {
    const operation = input.readAsync();
    const first = await clone(operation);
    if operation.cancel() { return u32(0); }
    const again = await operation;
    const observed = match &first.status {
        WitFutureRead.Value(value) => value,
        _ => u32(0)
    };
    return match again.release() {
        WitFutureRead.Value(value) => observed + value,
        _ => u32(0)
    };
}

export async fn cancelRead(input: WitFuture, delay: u32): u32 {
    const reader = input.readAsync();
    if delay != 0 { const _ = await suffix("yield"); }
    if !reader.cancel() || reader.cancel() { return u32(0); }
    return u32(1);
}

export async fn cancelWrite(delay: u32): u32 {
    let events = WitStream.pipe();
    const reader = events.takeReader();
    const writer = events.takeWriter();
    const outgoing = writer.writeAsync(u8(42));
    if delay != 0 { const _ = await suffix("yield"); }
    if !outgoing.cancel() || outgoing.cancel() { return u32(0); }
    const terminal = reader.poll();
    reader.release();
    return match terminal {
        WitStreamRead.Closed => u32(1),
        _ => u32(0)
    };
}

export async fn exchange(): u32 {
    let sum = u32(0);
    for (let i = 1; i <= 24; i += 1) {
        let events = WitStream.pipe();
        const reader = events.takeReader();
        const writer = events.takeWriter();
        const outgoing = writer.writeAsync(u8(i));
        const incoming = await reader.readAsync();
        const sent = await outgoing;
        match &incoming.status {
            WitStreamRead.Value(n) => { sum += u32(n); },
            _ => { return u32(0); }
        }
        const tx = sent.takeWriter();
        const rx = incoming.takeReader();
        tx.close();
        rx.release();
    }
    return sum;
}

export async fn discard(events: WitStream): u32 {
    const orphan = await events.readAsync();
    return match &orphan.status {
        WitStreamRead.Value(n) => u32(n) + 1,
        _ => u32(0)
    };
}

export async fn parallel(input: WitFuture): u32 {
    const doubled = doubleAsync(input);
    let events = WitStream.pipe();
    let answer = WitFuture.pipe();
    const stream = events.takeWriter();
    const future = answer.takeWriter();
    await listenAsync(events.takeReader(), answer.takeReader());
    const sent = await stream.writeAsync(u8(42));
    sent.close();
    const value = await doubled;
    const done = await future.writeAsync(value);
    done.close();
    return value;
}

export async fn receive(events: WitStream, answer: WitFuture): u32 {
    const incoming = events.readAsync();
    const reply = await answer.readAsync();
    const value = match reply.release() {
        WitFutureRead.Value(n) => n,
        _ => u32(0)
    };
    const event = await incoming;
    return match event.release() {
        WitStreamRead.Closed => value * 2,
        WitStreamRead.Value(byte) => value * 2 + u32(byte) + 1,
        WitStreamRead.Last(byte) => value * 2 + u32(byte) + 1,
        _ => u32(0)
    };
}

export async fn send(input: WitFuture): u32 {
    const value = await doubleAsync(input);
    let events = WitStream.pipe();
    let answer = WitFuture.pipe();
    const stream = events.takeWriter();
    const future = answer.takeWriter();
    await listenAsync(events.takeReader(), answer.takeReader());
    const byte = u8(value);
    const response = value + 1;
    const writing = stream.writeAsync(byte);
    const answering = future.writeAsync(response);
    const sent = await writing;
    match sent.close() {
        WitStreamWrite.Sent => {},
        WitStreamWrite.Last => {},
        _ => { return u32(0); }
    }
    const done = await answering;
    return match done.close() {
        WitFutureWrite.Sent => value + 2,
        _ => u32(0)
    };
}`)
  run(cli, 'component', 'bindings', 'world.wit', '--guest', './main', '-o', 'api.te')
  run(cli, 'component', 'build', 'api.te', '--wit', 'world.wit', '--guest', '--prod', '-o', 'app.wasm')
  run(cli, 'component', 'targets', 'app.wasm', '--wit', 'world.wit')
  // Direct composition allows the callee to receive the canonical cancelled
  // event. A dynamic provider uses a separate Wasmtime host call lifetime.
  run(cli, 'component', 'plug', 'app.wasm', '--plug', 'canceller.wasm', '-o', 'linked.wasm')
  run(cli, 'component', 'plug', 'app.wasm', '--plug', 'provider.wasm', '-o', 'generated.wasm')

  write('host.te', `import { openWasmHost, WasmImports, WasmTask } from "std/interop/wasm/runtime";
import { Json, integer, stringify } from "std/json";
import { readBytes } from "std/fs";
import { clone } from "std/memory";
import { args } from "std/process";
import { eprint } from "std/io";
import { toString } from "std/text";

fn pending(task: &WasmTask, phase: &string): Result<null, string> {
    for (let i = 0; i < 2; i += 1) {
        const poll = task.poll()?;
        if poll.done || poll.values.length != 0 { return Err("expected a pending call during " + phase); }
    }
    return Ok(null);
}

fn finish(task: &WasmTask, expected: int): Result<null, string> {
    const out = task.poll()?;
    if !out.done { return Err("still pending, expected " + toString(expected)); }
    if out.values.length != 1 { return Err("missing guest result, expected " + toString(expected)); }
    const actual = stringify(out.values[0])?;
    if actual != toString(expected) { return Err("expected " + toString(expected) + ", got " + actual); }
    return Ok(null);
}

fn run(): Result<null, string> {
    const input = args()?;
    const host = unsafe openWasmHost(input[0])?;
    defer { host.close(); }
    const source = host.load("source", readBytes("source.wasm")?)?;
    const other = host.load("other", readBytes("source.wasm")?)?;
    const peer = host.load("peer", readBytes("peer.wasm")?)?;
    const _ = host.load("waiter", readBytes("waiter.wasm")?)?;
    const links = new WasmImports { modules: ["peer", "waiter"] };
    const guest = host.load("guest", readBytes(input[1])?, links)?;
    for (let n = 1; n <= 12; n += 1) {
        const bytes = source.call("bytes")?;
        const number = source.call("number")?;
        const receiver = guest.startCall("receive", [clone(bytes[0]), clone(number[0])])?;
        pending(receiver, "future.read")?;
        // Another invocation of this instance must not reuse the suspended arena.
        const message = "Тейра 🪐 " + toString(n);
        const queued = guest.startCall("echo", [Json.String(clone(message))])?;
        pending(queued, "echo while waiting on future")?;
        source.call("resolve", [integer(n)])?;
        pending(receiver, "stream.read")?;
        pending(queued, "echo while waiting on stream")?;
        source.call("finish")?;
        if n % 2 == 0 {
            source.call("end")?;
            finish(receiver, n * 2)?;
        } else {
            // The pending read accepts the first byte of [0, 1, 128, 255].
            source.call("emit")?;
            finish(receiver, n * 2 + 1)?;
            source.call("end")?;
        }

        const echoed = queued.poll()?;
        if !echoed.done || echoed.values.length != 1 { return Err("queued echo did not resume"); }
        match &echoed.values[0] {
            Json.String(text) => { if text != message + "!" { return Err("corrupt echo"); } },
            _ => { return Err("missing echo"); }
        }
        if guest.call("immediate")?.length != 0 || guest.call("ready")?.length != 0 {
            return Err("unexpected payload from void task");
        }

        // The nested async WIT import must complete before either write.
        const sender = guest.startCall("send", source.call("number")?)?;
        pending(sender, "nested async import")?;
        source.call("resolve", [integer(n)])?;
        pending(sender, "stream.write")?;
        source.call("finish")?;
        // The peer requires its copies to be pending already. Completing the
        // second one first proves a parked writer leaves its sibling runnable.
        if n % 3 == 0 {
            const first = peer.call("result")?;
            if stringify(first[0])? != toString(n * 2 + 1) { return Err("wrong early future result"); }
            pending(sender, "stream.write after future.write")?;
        }
        const event = peer.call("next")?;
        if stringify(event[0])? != toString(n * 2) { return Err("wrong stream byte"); }
        if n % 3 != 0 {
            pending(sender, "future.write")?;
            const result = peer.call("result")?;
            if stringify(result[0])? != toString(n * 2 + 1) { return Err("wrong future result"); }
        }
        finish(sender, n * 2 + 2)?;

        // A pending import must leave other coroutines able to enter the
        // same guest's second import and write the independent stream.
        const parallel = guest.startCall("parallel", source.call("number")?)?;
        pending(parallel, "parallel import")?;
        const independent = peer.call("next")?;
        if stringify(independent[0])? != "42" { return Err("blocked sibling import"); }
        pending(parallel, "unresolved imported task")?;
        source.call("resolve", [integer(n)])?;
        pending(parallel, "resumed imported result")?;
        source.call("finish")?;
        const product = peer.call("result")?;
        if stringify(product[0])? != toString(n * 2) { return Err("wrong parallel result"); }
        finish(parallel, n * 2)?;
        const blocked = source.call("number")?;
        const trigger = source.call("bytes")?;
        const stopping = guest.startCall("abort", [clone(blocked[0]), clone(trigger[0])])?;
        pending(stopping, "pending cancellable subtask")?;
        source.call("end")?;
        finish(stopping, n)?;
        const closed = source.call("resolve", [integer(0)])?;
        if stringify(closed[0])? != "1" { return Err("cancelled import leaked its reader"); }
        source.call("finish")?;

        const cancelled = guest.call("before-start", source.call("number")?)?;
        if stringify(cancelled[0])? != toString(n) { return Err("cancelled import ran before its first poll"); }
        const neverStarted = source.call("resolve", [integer(42)])?;
        if stringify(neverStarted[0])? != "1" { return Err("unstarted import held its input"); }
        source.call("finish")?;

        const twice = guest.startCall("repeated", source.call("number")?)?;
        pending(twice, "first of two awaits")?;
        source.call("resolve", [integer(n)])?;
        finish(twice, n * 2)?;
        source.call("finish")?;

        for (let delay = 0; delay < 2; delay += 1) {
            const reader = source.call("number")?;
            const cancelled = guest.call("cancel-read", [clone(reader[0]), integer(delay)])?;
            if stringify(cancelled[0])? != "1" { return Err("reader was not cancelled"); }
            const dropped = source.call("resolve", [integer(42)])?;
            if stringify(dropped[0])? != "1" { return Err("cancelled reader still live"); }
            source.call("finish")?;
            const sent = guest.call("cancel-write", [integer(delay)])?;
            if stringify(sent[0])? != "1" { return Err("cancelled writer still live"); }
        }
        const total = guest.call("exchange")?;
        if stringify(total[0])? != "300" { return Err("incorrect sibling stream transfers"); }

        const discard = guest.startCall("discard", source.call("bytes")?)?;
        pending(discard, "unclaimed completion")?;
        source.call("emit")?;
        finish(discard, 1)?;
        const ended = source.call("emit")?;
        if stringify(ended[0])? != "1" { return Err("unclaimed completion held its reader"); }
        source.call("end")?;
    }
    if input[1] == "generated.wasm" {
        // The second call was polled, but the provider's backpressure
        // prevents it from accepting any parameters before cancellation.
        const x = source.call("number")?;
        const y = other.call("number")?;
        const gate = source.call("bytes")?;
        const pair = guest.startCall("queued-import", [clone(x[0]), clone(y[0]), clone(gate[0])])?;
        pending(pair, "provider backpressure")?;
        source.call("end")?;
        finish(pair, 13)?;
        const lost = other.call("resolve", [integer(42)])?;
        if stringify(lost[0])? != "1" { return Err("queued import did not release its reader"); }
        other.call("finish")?;
        const stopped = source.call("resolve", [integer(42)])?;
        if stringify(stopped[0])? != "1" { return Err("running import did not release its reader"); }
        source.call("finish")?;
    }
    return Ok(null);
}

fn main(): int => match run() {
    Ok(_) => 0,
    Err(error) => { eprint(error); 1 }
};`)
  for (const file of ['linked.wasm', 'generated.wasm']) {
    run(cli, 'run', 'host.te', '--memory-check', '--', provider, file)
  }
})
