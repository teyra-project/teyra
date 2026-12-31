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
  const bytes = require('node:fs').readFileSync(process.argv[1])
  const module = new WebAssembly.Module(bytes)
  assert.deepEqual(WebAssembly.Module.imports(module), [])
  const tasks = new WebAssembly.Instance(module).exports
  function check() {
    assert.equal(tasks.exercise(2), 2)
    assert.equal(tasks.exercise(1), 3)
    assert.equal(tasks.exercise(-7), -7)
    assert.equal(tasks.exercise(0), 0)
    assert.equal(tasks.steps(), 3)
    assert.equal(tasks.fanout(), 213)
    assert.equal(tasks.groupCancel(), 22)
  }
  check()
  const size = tasks.memory.buffer.byteLength
  for (let i = 0; i < 1000; i++) check()
  assert.equal(tasks.memory.buffer.byteLength, size)
}

test('LLVM wasm32 tasks park, wake and release owned coroutine frames without host imports', t => {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'teyra guest tasks ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_tasks.te', import.meta.url)
  copyFileSync(fixture, join(cwd, 'tasks.te'))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  for (const flags of [['--prod'], ['--wasm-opt', '0']]) {
    const file = flags[0] === '--prod' ? 'release.wasm' : 'debug.wasm'
    const build = spawnSync(cli, ['build', 'tasks.te', '--target', 'wasm32-unknown-unknown',
      '--lib', ...flags, '-o', file], { cwd, env, encoding: 'utf8', timeout: 120000 })
    assert.equal(build.status, 0, build.error?.message ?? build.stdout + build.stderr)
    // An accidental spin on an empty queue must fail the test deterministically.
    const run = spawnSync(process.execPath, ['--input-type=commonjs', '-e', '(' + checkTaskModule + ')()', file],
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
  for (const [fixture, name] of [['async', 'source'], ['wait-peer', 'peer'], ['wait-for-number', 'waiter']]) {
    const source = new URL('../../runtime/wasm-host/tests/' + fixture + '.wat', import.meta.url)
    run(tools, 'parse', fileURLToPath(source), '-o', name + '.wasm')
  }

  write('world.wit', `package tests:pending;
world app {
    import double: async func(input: future<u32>) -> u32;
    import listen: async func(events: stream<u8>, answer: future<u32>);
    export echo: async func(text: string) -> string;
    export receive: async func(events: stream<u8>, answer: future<u32>) -> u32;
    export send: async func(input: future<u32>) -> u32;
}`)
  write('main.te', `import {
    WitStream, WitFuture, WitStreamRead, WitFutureRead,
    WitStreamWrite, WitFutureWrite, double, listen
} from "./api";

export fn echo(text: string): string => text + "!";

export fn receive(events: WitStream, answer: WitFuture): u32 {
    const reply = answer.read();
    answer.release();
    const value = match reply {
        WitFutureRead.Value(n) => n,
        _ => u32(0)
    };
    const event = events.read();
    events.release();
    return match event {
        WitStreamRead.Closed => value * 2,
        WitStreamRead.Value(byte) => value * 2 + u32(byte) + 1,
        WitStreamRead.Last(byte) => value * 2 + u32(byte) + 1,
        _ => u32(0)
    };
}

export fn send(input: WitFuture): u32 {
    const value = double(input);
    let events = WitStream.pipe();
    let answer = WitFuture.pipe();
    const stream = events.takeWriter();
    const future = answer.takeWriter();
    listen(events.takeReader(), answer.takeReader());
    const sent = stream.write(u8(value));
    stream.close();
    match sent {
        WitStreamWrite.Sent => {},
        WitStreamWrite.Last => {},
        _ => { return u32(0); }
    }
    const done = future.write(value + 1);
    future.close();
    return match done {
        WitFutureWrite.Sent => value + 2,
        _ => u32(0)
    };
}`)
  run(cli, 'component', 'bindings', 'world.wit', '--guest', './main', '-o', 'api.te')
  run(cli, 'component', 'build', 'api.te', '--wit', 'world.wit', '--guest', '--prod', '-o', 'app.wasm')
  run(cli, 'component', 'targets', 'app.wasm', '--wit', 'world.wit')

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
    if !out.done || out.values.length != 1 || stringify(out.values[0])? != toString(expected) {
        return Err("unexpected guest completion");
    }
    return Ok(null);
}

fn run(): Result<null, string> {
    const input = args()?;
    const host = unsafe openWasmHost(input[0])?;
    defer { host.close(); }
    const source = host.load("source", readBytes("source.wasm")?)?;
    const peer = host.load("peer", readBytes("peer.wasm")?)?;
    const _ = host.load("waiter", readBytes("waiter.wasm")?)?;
    const links = new WasmImports { modules: ["peer", "waiter"] };
    const guest = host.load("guest", readBytes("app.wasm")?, links)?;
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

        // The nested async WIT import must complete before either write.
        const sender = guest.startCall("send", source.call("number")?)?;
        pending(sender, "nested async import")?;
        source.call("resolve", [integer(n)])?;
        pending(sender, "stream.write")?;
        source.call("finish")?;
        const event = peer.call("next")?;
        if stringify(event[0])? != toString(n * 2) { return Err("wrong stream byte"); }
        pending(sender, "future.write")?;
        const result = peer.call("result")?;
        if stringify(result[0])? != toString(n * 2 + 1) { return Err("wrong future result"); }
        finish(sender, n * 2 + 2)?;
    }
    return Ok(null);
}

fn main(): int => match run() {
    Ok(_) => 0,
    Err(error) => { eprint(error); 1 }
};`)
  run(cli, 'run', 'host.te', '--memory-check', '--', provider)
})
