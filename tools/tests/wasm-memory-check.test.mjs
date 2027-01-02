import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { cpSync, existsSync, mkdtempSync, readFileSync, rmSync, statSync, unlinkSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, dirname, join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const fixture = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_memory_check.te', import.meta.url), 'utf8')
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']

function project(t, backend, source, mvp, flags = [], std) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-wasm-checks-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (std) {
    env.TEYRA_STD_SOURCE_DIR = std
    delete env.TEYRA_STD_BUNDLE
    delete env.TEYRA_STD_MANIFEST
  }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'clang-is-absent')
  const main = join(cwd, 'main.te')
  writeFileSync(main, source)
  const path = join(cwd, 'guest.wasm')
  function build(checked, reject = false, providers = {}) {
    const args = ['build', 'main.te', '--lib', '--prod', '--target', 'wasm32-unknown-unknown',
      '--wasm-backend', backend, '-o', 'guest.wasm']
    args.push(...flags)
    if (mvp) args.push('--wasm-features', 'none')
    if (checked) args.push('--memory-check')
    const p = spawnSync(compiler, args, { cwd, env, encoding: 'utf8', timeout: 90000 })
    assert.equal(p.status, reject ? 1 : 0, p.error?.message ?? p.stdout + p.stderr)
    if (reject) {
      assert.match(p.stderr, reject === true ? /allocation-check APIs require --memory-check/ : reject)
      return
    }
    if (process.env.WASM_TOOLS) {
      execFileSync(process.env.WASM_TOOLS, mvp ? ['validate', '--features=mvp', path] : ['validate', path])
    }
    const bytes = readFileSync(path)
    const module = new WebAssembly.Module(bytes)
    const imports = Object.entries(providers).flatMap(([module, functions]) =>
      Object.keys(functions).map(name => ({ module, name, kind: 'function' })))
    assert.deepEqual(WebAssembly.Module.imports(module), imports)
    return { bytes, fresh: () => new WebAssembly.Instance(module, providers).exports }
  }
  return { main, path, build }
}

const counts = e => [e.total(), e.live(), e.strings(), e.arrays()]

for (const backend of backends) {
  for (const checked of [false, true]) {
    test(backend + ' reads aligned wall-clock results, checked=' + checked, t => {
      const source = `
import { unixMillis } from "std/time";
export native fn time(): i64 => unixMillis();
export native fn repeated(): i64 {
    let total = i64(0);
    for (let i = 0; i < 20000; i += 1) { total += unixMillis(); }
    return total;
}`
      let guest, sec = 130n, ns = 999999999, calls = 0
      const providers = { 'wasi:clocks/wall-clock@0.2.0': {
        now (address) {
          assert.equal(address & 7, 0)
          const memory = new DataView(guest.memory.buffer)
          memory.setBigUint64(address, sec, true)
          memory.setUint32(address + 8, ns, true)
          calls++
        }
      } }
      const { fresh } = project(t, backend, source, true).build(checked, false, providers)
      guest = fresh()
      assert.equal(guest.repeated(), 20000n * 130999n)
      assert.equal(calls, 20000)
      sec = 0n
      ns = 999999
      assert.equal(guest.time(), 0n)
      sec = 9223372036854775n
      ns = 807999999
      assert.equal(guest.time(), 9223372036854775807n)
      for (const [seconds, nanos] of [[0n, 1000000000], [sec, 808000000], [sec + 1n, 0]]) {
        guest = fresh()
        sec = seconds
        ns = nanos
        assert.throws(() => guest.time(), WebAssembly.RuntimeError)
      }
    })
  }

  test(backend + ' resolves explicit calendars without system locale or time zone data', t => {
    const source = `
import { Intl } from "std/intl";
import { PlainDate } from "std/time";
import { currentLocale, currentTimeZone, refreshLocalTime } from "std/time/local";
import { snapshot } from "std/system/localization";
import { liveAllocationCount } from "std/testing";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

export native fn run(): int {
    match snapshot() {
        Ok(_) => { return -1; },
        Err(_) => {}
    }
    refreshLocalTime();
    if currentLocale() != "en-US" || currentTimeZone().id() != "UTC" { return -2; }
    const clock = Intl.DateTimeFormat("ru", {
        day: "numeric", month: "long", timeZone: "UTC"
    }) else return -3;
    const date = PlainDate.make(2024, 1, 5) else return -4;
    if clock.format(date) != "5 января" || clock.format(&date) != "5 января" { return -5; }
    return clock.firstDayOfWeek;
}

export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const providers = { 'wasi:random/random@0.2.0': { 'get-random-u64': () => 521n } }
    const { fresh } = project(t, backend, source, true, ['--wasm-primary-bytes', '33554432'])
      .build(true, false, providers)
    const guest = fresh()
    assert.equal(guest.run(), 1)
    assert.equal(guest.run(), 1)
    assert.equal(guest.close(), 0n)
  })

  test(backend + ' widens explicit borrows for direct and indirect calls across suspension', t => {
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import { share, read, write } from "std/memory";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

struct Item { name: string; visits: Shared<int>; }
struct Other { title: string; }
type Narrow = int | Item;
type Choice = Other | Item | int | null;

fn score(value: &Choice): int {
    return match &value {
        item: Item => {
            if item.name != "kept" { return -42; }
            write(item.visits, n => { n += 1; });
            return 3;
        },
        n: int => n,
        _ => -1
    };
}

async fn compute(): int {
    const visits = share(0);
    const items = [new Item { name: "kept", visits: visits }];
    const n = 17;
    const small: Narrow = 17;
    const reader = score;
    const a = score(&items[0]);
    const b = score(&n);
    await sleep(0);
    const c = reader(&items[0]);
    const d = reader(&small);
    const old = match &small { i: int => i, _ => -2 };
    return a + b + c + d + old + read(items[0].visits, count => count);
}

export native fn run(): int {
    const job = compute();
    const _ = runReady(64);
    return match job.poll() { Poll.Ready(n) => n, _ => -1 };
}
export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const guest = fresh()
    for (let i = 0; i < 50; ++i) assert.equal(guest.run(), 59)
    assert.equal(guest.close(), 0n)
  })

  test(backend + ' confines guest drawing to the host backend without desktop imports', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_render.te', import.meta.url), 'utf8')
    const { fresh } = project(t, backend, source, true).build(true)
    const guest = fresh()
    assert.equal(guest.probe(), 42)
    assert.equal(guest.probe(), 42)
    assert.equal(guest.close(), 0n)
  })

  test(backend + ' inherits file capabilities across suspension without ambient IO', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_files.te', import.meta.url), 'utf8')
    const { fresh } = project(t, backend, source, true).build(true)
    const guest = fresh()
    assert.equal(guest.run(), 7)
    assert.equal(guest.run(), 7)
    assert.equal(guest.close(), 0n)
  })

  test(backend + ' shares function imports by namespace, field and checked signature', t => {
    const source = `
import native fn first(): u64 from "wasm/wasi:clocks/monotonic-clock@0.2.0" as "now";
import native fn duplicate(): u64 from "wasm/wasi:clocks/monotonic-clock@0.2.0" as "now";
import native fn other(): u64 from "wasm/device" as "now";
export native fn run(): u64 {
    const a = unsafe first();
    const b = unsafe other();
    return a + b + unsafe duplicate();
}`
    let tick = 0n
    const providers = {
      'wasi:clocks/monotonic-clock@0.2.0': { now: () => ++tick },
      device: { now: () => 77n }
    }
    const { fresh } = project(t, backend, source, true).build(true, false, providers)
    const guest = fresh()
    assert.equal(guest.run(), 80n)
    assert.equal(guest.run(), 84n)
    assert.equal(tick, 4n)
  })

  test(backend + ' checks transfer capabilities without a thread runtime', t => {
    const source = `
import { Send, Sync, assertSend, assertSync } from "std/tasks/workers";
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

async fn counted(): int {
    const pages = assertSend([["first"], ["second", "third"]]);
    const ready = assertSync("read only");
    await sleep(0);
    if !ready || pages[0][0] != "first" { return -2; }
    return pages[1][1].length;
}

export native fn run(): int {
    const job = counted();
    const _ = runReady(32);
    return match job.poll() { Poll.Ready(n) => n, _ => -1 };
}
export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const guest = fresh()
    assert.equal(guest.run(), 5)
    assert.equal(guest.close(), 0n)
    project(t, backend, `
import { assertSend } from "std/tasks/workers";
import { share } from "std/memory";
export native fn transfer() {
    const handle = assertSend(share(5));
}`, true).build(true, /Send|sendable|Shared/)
  })

  test(backend + ' snapshots nested record fields only when construction completes', t => {
    // The many constructors fit in a single local buffer. They must not
    // overwrite live arguments, captured strings or a pending outer field.
    const steps = Array.from({ length: 50 }, (_, i) =>
      `n += diff(new Sample { pos: ${i}, left: new Lane { a: ${i}, b: 5, c: 6, d: 7, e: 8 },
        right: new Lane { a: 11, b: 12, c: 13, d: 14, e: ${i + 3} } });`).join('\n    ')
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import { toString } from "std/text";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

struct Lane { a: int; b: int; c: int; d: int; e: int; }
struct Sample { pos: int; left: Lane; right: Lane; }
struct Pair { first: string; second: string; }
struct Row { prefix: string; columns: Pair; suffix: string; }

fn diff(value: Sample): int {
    if value.pos != value.left.a || value.left.e != 8 || value.right.a != 11 {
        panic("overlapping record storage");
    }
    return value.right.e - value.left.a;
}

export native fn many(): int {
    let n = 0;
    ${steps}
    return n;
}

async fn second(id: int): Result<string, string> {
    await sleep(0);
    if id < 0 { return Err(toString(id)); }
    return Ok(toString(id + 2));
}

async fn read(id: int): Result<int, string> {
    const row = new Row {
        prefix: toString(id),
        columns: new Pair { first: toString(id + 1), second: (await second(id))? },
        suffix: toString(id + 3)
    };
    if row.prefix != toString(id) || row.columns.first != toString(id + 1) ||
        row.columns.second != toString(id + 2) || row.suffix != toString(id + 3) {
        panic("corrupted suspended record");
    }
    return Ok(id);
}

export native fn check(id: int): int {
    const job = read(id);
    const _ = runReady(64);
    return match job.poll() {
        Poll.Ready(data) => match data {
            Ok(value) => value,
            Err(message) => message == toString(id) ? -2 : -3
        },
        _ => -1
    };
}
export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    for (const id of [8, -8, 0, -7, 50]) {
      assert.equal(a.many(), 150)
      assert.equal(a.check(id), id < 0 ? -2 : id)
    }
    assert.equal(a.close(), 0n)
  })

  test(backend + ' retires wide guest temporaries across repeated results and suspension', t => {
    const steps = Array.from({ length: 72 }, (_, i) =>
      (i % 9 === 6 ? 'await sleep(0);\n    ' : '') + `sum += read(entry(${i}, fail)?);`).join('\n    ')
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import { toString } from "std/text";

import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

struct Entry {
    serial: int;
    text: string;
    fields: int[];
    label: string;
    indexes: int[];
    codes: int[];
}

fn entry(i: int, fail: int): Result<Entry, string> {
    if i == fail { return Err(toString(i)); }
    return Ok(new Entry {
        serial: i, text: toString(i), fields: [i, i + 1], label: "copy",
        indexes: [i + 2], codes: [i + 3]
    });
}

fn read(e: &Entry): int {
    if e.text != toString(e.serial) || e.label != "copy" || e.fields[0] != e.serial ||
        e.indexes[0] != e.serial + 2 || e.codes[0] != e.serial + 3 {
        panic("corrupted owner");
    }
    return e.serial;
}

async fn group(fail: int): Result<int, string> {
    await sleep(0);
    let sum = 0;
    ${steps}
    return Ok(sum);
}

export native fn execute(fail: int): int {
    const job = group(fail);
    const _ = runReady(1024);
    return match job.poll() {
        Poll.Ready(data) => match data {
            Ok(value) => value,
            Err(message) => message == toString(fail) ? -2 : -3
        },
        _ => -1
    };
}

export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    for (const i of [7, 71, -1, 0, -1]) assert.equal(a.execute(i), i < 0 ? 2556 : -2)
    assert.equal(a.close(), 0n)
  })

  test(backend + ' widens each spread item before copying fixed, dynamic and temporary arrays', t => {
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { expect, liveAllocationCount } from "std/testing";
import { share, read, write } from "std/memory";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

struct Page { title: string; visits: Shared<int>; }
struct Section { pages: Page[]; }
type Entry = Page | Section;

fn labels(calls: &Shared<int>): string[] {
    write(calls, count => { count += 1; });
    return ["first", "second"];
}

async fn merge(): int {
    const visits = share(1);
    const pages = [new Page { title: "home", visits: visits }];
    const fixed: string[2] = ["a", "b"];
    const empty: int[] = [];
    const ints = [9, 11];
    const calls = share(0);
    const all: Entry[] = [...pages, new Section { pages: [...pages] }, ...pages];
    const names: (string | null)[] = [null, ...fixed, ...labels(calls), null];
    const numbers: (int | null)[] = [...empty, null, ...ints, null];
    await sleep(0);
    expect(all.length).toBe(3);
    match &all[2] {
        page: Page => { write(page.visits, n => { n += 1; }); },
        _ => { panic("wrong page tag"); }
    }
    match &all[1] {
        section: Section => { expect(section.pages[0].title).toBe("home"); },
        _ => { panic("wrong section tag"); }
    }
    expect(read(pages[0].visits, n => n)).toBe(2);
    expect(names[0] == null).toBeTrue();
    expect(names[1] ?? "").toBe("a");
    expect(names[4] ?? "").toBe("second");
    expect(names[5] == null).toBeTrue();
    expect(fixed[1]).toBe("b");
    expect(numbers.length).toBe(4);
    expect(numbers[2] ?? 0).toBe(11);
    return read(calls, n => n);
}

export native fn run(): int {
    const task = merge();
    const _ = runReady(32);
    return match task.poll() { Poll.Ready(n) => n, _ => -1 };
}

export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    for (let i = 0; i < 50; ++i) assert.equal(a.run(), 1)
    assert.equal(a.close(), 0n)
  })

  test(backend + ' owns each suspended array element until the final allocation or early error', t => {
    const calls = Array.from({ length: 35 }, (_, i) => `(await item(${i}, fail))?`).join(',\n        ')
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import { toString } from "std/text";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

async fn item(i: int, fail: int): Result<string, string> {
    await sleep(0);
    if i == fail { return Err(toString(i)); }
    return Ok(toString(i));
}
async fn items(fail: int): Result<string[], string> {
    const values: string[] = [
        ${calls}
    ];
    return Ok(values);
}
export native fn run(fail: int): int {
    const job = items(fail);
    const _ = runReady(1024);
    return match job.poll() {
        Poll.Ready(data) => match data {
            Ok(values) => values.length == 35 && values[0] == "0" && values[31] == "31" && values[34] == "34" ? 1 : -2,
            Err(message) => message == toString(fail) ? 2 : -3
        },
        _ => -1
    };
}
export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    assert.equal(a.run(3), 2)
    assert.equal(a.run(34), 2)
    assert.equal(a.run(-1), 1)
    assert.equal(a.run(0), 2)
    assert.equal(a.run(-1), 1)
    assert.equal(a.close(), 0n)
  })

  test(backend + ' constructs independent large literal arrays without stack-sized buffers on MVP', t => {
    const list = (n, item) => JSON.stringify(Array.from({ length: n }, (_, i) => item(i)))
    const source = `
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";
fn names(): string[] => ${list(2125, i => i === 2112 ? 'тепло 🌙' : i % 2 ? 'B' : 'A')};
fn words(): u16[] => ${list(2051, i => i === 2049 ? 65535 : i % 3)};
fn bytes(): u8[] => ${list(32, i => i)};
fn flags(): bool[] => ${list(32, i => i % 2 === 0)};
fn sizes(): f64[] => ${list(32, i => i + 0.5)};
async fn testTables(index: int): bool {
    let mutableNames = names();
    let mutableWords = words();
    mutableNames[index] = "new";
    mutableWords[2049] = 2;
    await sleep(0);
    const a = names();
    const b = words();
    return a[index] == "тепло 🌙" && mutableNames[index] == "new" &&
        b[2049] == 65535 && mutableWords[2049] == 2 && bytes()[14] == 14 &&
        flags()[30] && !flags()[29] && sizes()[11] == 11.5;
}
export native fn run(index: int): int {
    const job = testTables(index);
    const _ = runReady(8);
    return match job.poll() { Poll.Ready(ok) => ok ? 1 : 0, _ => -1 };
}
export native fn close(): u64 { unsafe end(); return liveAllocationCount(); }`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    const b = fresh()
    assert.equal(a.run(2112), 1)
    assert.equal(a.run(2112), 1)
    assert.equal(a.close(), 0n)
    assert.equal(b.run(2112), 1)
    assert.equal(b.close(), 0n)
  })

  test(backend + ' preserves IEEE bits across suspension and handles whole-word counts on MVP', t => {
    const source = `
import {
    float32Bits, float32FromBits, float64Bits, float64FromBits,
    leadingZeros, trailingZeros, populationCount
} from "std/raw";
import { sleep, runReady, Poll } from "std/tasks";
import { liveAllocationCount } from "std/testing";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

async fn check(lo: u32, hi: u64): bool {
    const x = float32FromBits(lo);
    const y = float64FromBits(hi);
    await sleep(0);
    return float32Bits(x) == lo && float64Bits(y) == hi;
}

export native fn verify(lo: u32, hi: u64): int {
    const task = check(lo, hi);
    const _ = runReady(16);
    return match task.poll() {
        Poll.Ready(ok) => ok ? 1 : 0, _ => -1
    };
}

export native fn encode32(x: f32): u32 => float32Bits(x);
export native fn decode64(x: u64): f64 => float64FromBits(x);

export native fn counts(x: u64): int {
    const l = unsafe leadingZeros(x);
    const r = unsafe trailingZeros(x);
    const n = unsafe populationCount(x);
    return l * 10000 + r * 100 + n;
}

export native fn close(): u64 {
    unsafe end();
    return liveAllocationCount();
}`
    const { fresh } = project(t, backend, source, true).build(true)
    const e = fresh()
    assert.equal(e.encode32(-1.5) >>> 0, 0xbfc00000)
    assert.equal(e.decode64(0x4008000000000000n), 3)
    for (const [lo, hi] of [
      [0, 0n], [1, 1n], [0x80000000, 0x8000000000000000n],
      [0x7f800000, 0xfff0000000000000n], [0x7fc0abcd, 0x7ff8000000000123n],
      [0xff801234, 0xfff0000000000123n]
    ]) assert.equal(e.verify(lo, hi), 1)
    assert.equal(e.counts(0n), 646400)
    assert.equal(e.counts(0x8000000000000004n), 202)
    assert.equal(e.counts(0x10n), 590401)
    assert.equal(e.counts(-1n), 64)
    assert.equal(e.close(), 0n)
  })

  test(backend + ' runs SDK expectations inside guest tasks without a process report descriptor', t => {
    const source = `
import { expect, checkCount, liveAllocationCount } from "std/testing";
import { sleep, runReady, Poll } from "std/tasks";
import native fn end(): void from "wasm/teyra.cabi" as "runtimeEnd";

async fn exercise(value: int): int {
    await sleep(0);
    expect([value, value + 1]).toBe([5, 6]);
    expect("a\\u0000b".length).toBe(3);
    return checkCount();
}

export native fn run(value: int): int {
    const job = exercise(value);
    const _ = runReady(16);
    return match job.poll() {
        Poll.Ready(total) => total, _ => -1
    };
}

export native fn close(): u64 {
    unsafe end();
    return liveAllocationCount();
}`
    const { fresh } = project(t, backend, source, true).build(true)
    const a = fresh()
    const b = fresh()
    assert.equal(a.run(5), 2)
    assert.equal(a.run(5), 4)
    assert.throws(() => fresh().run(4), WebAssembly.RuntimeError)
    assert.equal(b.run(5), 2)
    assert.equal(a.close(), 0n)
    assert.equal(b.close(), 0n)
  })

  for (const mvp of [true, false]) {
    test(backend + ' keeps memory checks per instance across exports, tasks and cancellation ' + (mvp ? 'MVP' : 'default'), t => {
      const { build, path } = project(t, backend, fixture, mvp)
      const { bytes, fresh } = build(true)
      if (mvp) {
        assert.deepEqual(build(true).bytes, bytes)
        build(false, true)
        assert.deepEqual(readFileSync(path), bytes)
      }
      const e = fresh()
      const independent = fresh()
      assert.deepEqual(counts(e), [0n, 0n, 0n, 0n])
      assert.equal(e.scalar(41), 42)
      assert.equal(e.allocate(4), 9)
      assert.ok(e.total() > 0n)
      assert.equal(e.live(), 0n)
      assert.equal(e.texts(12), 6)
      assert.equal(e.values(12), 1)
      assert.deepEqual([e.strings(), e.arrays()], [1n, 1n])
      assert.equal(e.live(), 0n)
      const before = e.total()
      assert.equal(e.task(0), 42)
      assert.equal(e.task(1), 1)
      assert.ok(e.total() > before)
      const initial = e.memory.buffer.byteLength
      const live = e.live()
      if (backend === 'llvm') assert.equal(live, 0n)
      for (let i = 0; i < 1001; ++i) {
        assert.equal(e.allocate(i), 2 * i + 1)
        assert.equal(e.task(i % 2), i % 2 ? 1 : 42)
        assert.equal(e.live(), live)
      }
      assert.equal(e.memory.buffer.byteLength, initial)
      assert.deepEqual(counts(independent), [0n, 0n, 0n, 0n])

      for (const kind of [0, 1, 2]) {
        const guarded = fresh()
        guarded.enter(kind)
        guarded.enter(kind)
        guarded.leave(kind)
        assert.equal(guarded.scalar(41), 42)
        assert.deepEqual(counts(guarded), [0n, 0n, 0n, 0n])
        assert.equal(independent.allocate(2), 5)
        const action = [guarded.allocate, guarded.texts, guarded.values][kind]
        assert.throws(() => action(12), WebAssembly.RuntimeError)
        const balanced = fresh()
        balanced.enter(kind)
        balanced.enter(kind)
        balanced.leave(kind)
        balanced.leave(kind)
        assert.equal(balanced.allocate(4), 9)
        assert.throws(() => balanced.leave(kind), WebAssembly.RuntimeError)
      }
    })
  }

  test(backend + ' supports allocation queries without a heap and rejects them without the flag', t => {
    const source = 'import { allocationCount } from "std/testing";\n' +
      'export native fn count(): u64 => allocationCount();\n'
    const { build } = project(t, backend, source, true)
    build(false, true)
    assert.equal(build(true).fresh().count(), 0n)
  })
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct uses stable tags, typed keys and empty callbacks without allocating ' + (mvp ? 'MVP' : 'default'), t => {
      const source = `
      import { allocationCount, liveAllocationCount, beginNoAllocations, endNoAllocations } from "std/testing";
      import { Context } from "std/context";
      import { Step, spawnStep, runReady } from "std/tasks";
      enum Mode { Ready, Closed }
      fn check(items: &string[]) {
          if items.length != 2 || items[1] != "guest" { panic("stale context"); }
      }
      fn swap(old: &string[]) {
          if !Context<string[]>.typed().set(["new"]) { panic("lost context"); }
          check(old);
      }
      fn shadow(old: &string[]) {
          const ctx = Context<string[]>.typed();
          const size = ctx.with(["inner"], () => Context<string[]>.typed().require().length);
          if size != 1 { panic("inner context"); }
          check(old);
      }
      fn verify() {
          if !Context<string[]>.typed().inspect(check) { panic("lost active cell"); }
      }
      fn testKeys(sync: int): int {
          beginNoAllocations();
          let tag = Mode.Ready;
          for (let i = 0; i < 9; i += 1) {
              tag = tag == Mode.Ready ? Mode.Closed : Mode.Ready;
              if Context<int>.typed().has() != (sync == 0)
                  || Context<int>.typedLocal().has() != (sync == 1)
                  || Context<int>.typedSync().has() != (sync == 2) { panic("key alias"); }
          }
          endNoAllocations();
          return tag == Mode.Closed ? 10 : -1;
      }
      fn exercise(): int {
          const task = spawnStep(() => Step.Pending);
          task.onFinish(verify);
          const _ = runReady(1);
          beginNoAllocations();
          verify();
          if !task.cancel() { panic("lost task"); }
          endNoAllocations();
          const ctx = Context<string[]>.typed();
          if !ctx.inspect(shadow) || !ctx.set(["new"]) { return -2; }
          return ctx.require().length;
      }
      export native fn total(): u64 => allocationCount();
      export native fn live(): u64 => liveAllocationCount();
      export native fn keys(): int {
          const a = Context<int>.typed().with(1, () => testKeys(0));
          const b = Context<int>.typedLocal().with(2, () => testKeys(1));
          const c = Context<int>.typedSync().with(3, () => testKeys(2));
          return a + b + c;
      }
      export native fn writeDuringRead(): int {
          const ctx = Context<string[]>.typed();
          return ctx.with(["hello", "guest"], () => ctx.inspect(swap) ? 1 : -1);
      }
      export native fn checkTasks(): int {
          const ctx = Context<string[]>.typed();
          if ctx.inspect(check) || ctx.has() { return -1; }
          return ctx.with(["hello", "guest"], exercise);
      }`
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      for (let i = 0; i < 100; ++i) {
        assert.equal(e.keys(), 30)
        assert.equal(e.checkTasks(), 1)
        assert.equal(e.live(), 0n)
      }
      assert.ok(e.total() > 0n)
      assert.throws(() => e.writeDuringRead(), WebAssembly.RuntimeError)
    })
  }

  for (const mvp of [true, false]) {
    test('direct keeps local fixed arrays inline and spills overlapping frames ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_fixed_frames.te', import.meta.url), 'utf8')
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      assert.equal(e.repeated(1000), 1021000)
      assert.equal(e.points(1000), 7000)
      assert.equal(e.total(), 0n)
      assert.equal(e.copies(), 1000n)
      assert.equal(e.recursive(0), 11)
      assert.equal(e.total(), 0n)
      assert.equal(e.recursive(32), 891)
      assert.ok(e.total() > 0n)
      assert.equal(e.live(), 0n)
      for (let i = 0; i < 128; i++) {
        assert.equal(e.escaped(i), 209 + i)
        assert.equal(e.overlap(i % 2), i % 2 ? 83 : 112)
        assert.equal(e.live(), 0n)
        const before = e.total()
        assert.equal(e.repeated(3), 72)
        assert.equal(e.total(), before)
      }
    })
  }

  for (const mvp of [true, false]) {
    test('direct checks UTF-16 and map hits and misses without allocating ' + (mvp ? 'MVP' : 'default'), t => {
      const source = `
      import { Map } from "std/maps";
      import { HashSeed } from "std/hash";
      import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
      import { codeUnitAt } from "std/text";
      export native fn live(): u64 => liveAllocationCount();
      fn read(text: &string, at: int): int => match codeUnitAt(text, at) {
          Ok(n) => n,
          Err(error) => error == "code unit index out of bounds" ? -1 : -2
      };
      fn value(x: int): int | null => x == 0 ? null : x;
      fn checked(x: int): Result<int, int> {
          if x < 0 { return Err(-x); }
          return Ok(x);
      }
      export native fn run(n: int): int {
          let values = Map<string, int>.makeSeeded(new HashSeed { k0: 3, k1: 8 });
          values.setMove("key", 0);
          const key = "key";
          const text = "a🪐";
          beginNoAllocations();
          if read(text, -1) != -1 || read(text, 3) != -1
              || read(text, 1) != 55358 || read(text, 2) != 56976 { return -1; }
          for (let i = 0; i < n; i += 1) {
              if !values.has(key) || !values.update(key, it => { it += 1; }) { return -2; }
              if (values.get(key) ?? 0) != i + 1 || values.get("none") != null { return -3; }
              if (value(i) ?? 0) != i { return -4; }
              const k = match checked(-i) { Ok(ok) => ok, Err(err) => err };
              if k != i { return -5; }
          }
          const result = values.get(key) ?? -1;
          endNoAllocations();
          return result;
      }`
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      assert.equal(e.run(2000), 2000)
      assert.equal(e.live(), 0n)
    })
  }

  for (const mvp of [true, false]) {
    test('direct uses checked tuple offsets for usize reads and writes across await ' + (mvp ? 'MVP' : 'default'), t => {
      const source = `
      import { get, set } from "std/tuples";
      import { clone } from "std/memory";
      import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
      import { Future, Poll, deferred, runReady } from "std/tasks";
      export native fn live(): u64 => liveAllocationCount();
      export native fn scalar(n: int): int {
          beginNoAllocations();
          const empty: [] = ();
          const one: [int] = (7,);
          let values = (n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11);
          const saved = clone(values);
          values[10] = 42;
          const result = values[10] - saved[10] + empty.length + one[0] + saved[0];
          endNoAllocations();
          return result;
      }
      async fn resume(input: Future<int>): int {
          let pair = (42, "sequence");
          const old = get<auto, 0>(pair);
          const n = await input;
          set<auto, 0>(pair, n);
          const text = get<auto, 0 + 1>(pair);
          return old + pair[0] + text.length;
      }
      export native fn run(n: int): int {
          const sender = deferred<int>();
          const future = resume(sender.future());
          const _ = runReady(32);
          sender.resolve(n);
          const _ = runReady(32);
          return match future.poll() { Poll.Ready(value) => value, _ => -1 };
      }`
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      for (let n = 0; n < 100; n++) {
        assert.equal(e.scalar(n), n + 39)
        assert.equal(e.run(n), n + 50)
        assert.equal(e.live(), 0n)
      }
    })
  }

  for (const mvp of [true, false]) {
    test('direct preserves earlier arguments until an awaited operand exits ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_terminating_values.te', import.meta.url), 'utf8')
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      for (const mode of [0, 1, 2]) assert.equal(e.scrutinee(mode), [17, 21, 22][mode])
      for (let i = 0; i < 600; i++) {
        const method = i % 2, action = i % 3
        assert.equal(e.run(method, action), (method ? 12 : 32) * [1, -1, 0][action])
        assert.equal(e.live(), 0n)
      }
    })
  }

  test('direct gives required literal storage priority over cached tag words', t => {
    const size = (1048576 - 8 - 24) / 2
    const source = `
    enum Mode { On, Off }
    export native fn length(enabled: int): int {
        const mode = enabled == 1 ? Mode.On : Mode.Off;
        return mode == Mode.On ? "${'a'.repeat(size)}".length : 0;
    }`
    const instance = project(t, 'direct', source, true, ['--wasm-primary-bytes', '2097152']).build(true).fresh()
    assert.equal(instance.length(0), 0)
    assert.equal(instance.length(1), size)
  })

  test('direct counts physical detaches and distinguishes raw ABI buffers from managed values', t => {
    const source = `
    import { allocationCount, liveAllocationCount, arrayCloneCount, stringCloneCount } from "std/testing";
    import { clone } from "std/memory";
    export native fn total(): u64 => allocationCount();
    export native fn live(): u64 => liveAllocationCount();
    export native fn strings(): u64 => stringCloneCount();
    export native fn arrays(): u64 => arrayCloneCount();
    export native fn echo(value: string): string => value;
    fn edit(n: int): int {
        let original = [[n, n + 1]];
        const shared = clone(original);
        if original[0][0] != shared[0][0] { return -1; }
        original[0][0] += 1;
        return original[0][0] - shared[0][0];
    }
    export native fn repeat(n: int): int {
        const base = liveAllocationCount();
        for (let i = 0; i < n; i += 1) {
            if edit(i) != 1 || liveAllocationCount() != base { return -1; }
        }
        return n;
    }
    `
    const { fresh } = project(t, 'direct', source, true).build(true)
    const e = fresh()
    assert.equal(e.repeat(250), 250)
    assert.equal(e.arrays(), 500n)
    assert.equal(e.live(), 0n)
    const before = e.total()
    const ptr = e.cabi_realloc(0, 0, 1, 2)
    new Uint8Array(e.memory.buffer).set([65, 66], ptr)
    const result = e.echo(ptr, 2)
    const [p, n] = new Uint32Array(e.memory.buffer, result, 2)
    assert.equal(Buffer.from(e.memory.buffer, p, n).toString(), 'AB')
    e.cabi_post_echo(result)
    assert.equal(e.strings(), 0n)
    assert.equal(e.total() - before, 1n)
    assert.equal(e.live(), 0n)
  })
}

for (const backend of backends) {
  test(backend + ' rejects semantic clones but permits moves, views and fresh results in no-clone regions', t => {
    const source = `
    import { beginNoStringClones, endNoStringClones, beginNoArrayClones, endNoArrayClones,
        liveAllocationCount, stringCloneCount, arrayCloneCount } from "std/testing";
    import { clone } from "std/memory";

    struct Label { value: string; parts: int[]; }
    fn arrayValue(xs: int[]): int => xs.length;
    fn stringValue(s: string): int => s.length;
    fn arrayView(xs: &int[]): int => xs.length;
    fn stringView(s: &string): int => s.length;
    fn view(s: &string): int => stringValue(s);
    fn ownedValue(): string => "hello";
    fn moveText(x: &move string): string => x;
    fn moveGeneric<T>(x: &move T): T => x;
    fn moveBlock(x: &move string): string { return x; }
    fn plain(x: string): string => x;
    fn borrowed(x: &string): string => x;
    fn localVal(): string { let x = "hello"; return x; }
    export native fn run(n: int, block: bool): int {
        const text = "hello";
        let values = [1,2];
        const item = new Label {value: "hello", parts: [1,2]};
        if block { beginNoStringClones(); beginNoArrayClones(); }
        defer { if block { endNoArrayClones(); endNoStringClones(); } }
        if n == 0 { return stringValue(text); }
        if n == 1 { return arrayValue(values); }
        if n == 2 { return clone(text).length; }
        if n == 3 { return clone(values).length; }
        if n == 4 { return stringView(text) + arrayView(values); }
        if n == 5 { return stringValue("hello") + arrayValue([1,2]); }
        if n == 6 { return stringValue(item.value); }
        if n == 7 { return view(text); }
        if n == 8 { const copy = text; return copy.length; }
        if n == 9 { return stringValue(ownedValue()); }
        if n == 10 { return stringValue(values[0] == 1 ? text : ""); }
        if n == 11 { return stringValue(text + ""); }
        if n == 12 { return stringValue(values[0] == 2 ? text : "ok"); }
        if n == 13 { return stringView(item.value); }
        if n == 14 { const xs = [text]; return xs[0].length; }
        if n == 15 { let copy = "new"; copy = text; return copy.length; }
        if n == 16 { const ref = &text; return ref.length; }
        if n == 17 { const word = new Label {value: text, parts: []}; return word.value.length; }
        if n == 18 { const xs = ["hey"]; return stringValue(xs[0]); }
        if n == 19 { const xs = ["hey"]; return stringView(xs[0]); }
        if n == 20 { return moveText(text).length; }
        if n == 21 { return moveGeneric(text).length; }
        if n == 22 { return moveBlock(text).length; }
        if n == 23 { return plain("hello").length; }
        if n == 24 { return borrowed(text).length; }
        if n == 25 { return localVal().length; }
        return -1;
    }
    export native fn live(): u64 => liveAllocationCount();
    export native fn strings(): u64 => stringCloneCount();
    export native fn arrays(): u64 => arrayCloneCount();
    `
    const { fresh } = project(t, backend, source, true).build(true)
    const copies = new Set([0, 2, 3, 6, 7, 8, 10, 14, 15, 17, 18, 24])
    const expected = [5, 2, 5, 2, 7, 7, 5, 5, 5, 5, 5, 5, 2, 5, 5, 5, 5, 5, 3, 3, 5, 5, 5, 5, 5, 5]
    for (const [i, value] of expected.entries()) {
      const guest = fresh()
      assert.equal(guest.run(i, 0), value, 'result for case ' + i)
      assert.equal(guest.live(), 0n)
      // The direct backend can still share the payload. Only a real
      // detach increments the counters, covered separately below.
      const physical = backend === 'llvm' && copies.has(i)
      assert.equal(guest.strings(), physical && i !== 3 ? 1n : 0n)
      assert.equal(guest.arrays(), physical && i === 3 ? 1n : 0n)
      if (copies.has(i)) {
        assert.throws(() => guest.run(i, 1), WebAssembly.RuntimeError, 'copy for case ' + i)
      } else {
        assert.equal(guest.run(i, 1), value, 'move or read for case ' + i)
        assert.equal(guest.live(), 0n)
      }
    }
  })

  test(backend + ' refuses local and synchronous defaults and releases rejected captures', t => {
    const source = `
    import { Context } from "std/context";
    import { liveAllocationCount } from "std/testing";
    fn reject(ctx: Context<string>, value: string): bool {
        if ctx.initDefault(value, () => { panic(value); }) { return false; }
        if ctx.has() || ctx.clearDefault() { return false; }
        return ctx.with(value, () => ctx.require() == value) && !ctx.has();
    }
    export native fn probe(): bool => reject(Context<string>.makeLocal(), "local")
        && reject(Context<string>.makeSync(), "sync") && reject(Context<string>.typedLocal(), "typed")
        && reject(Context<string>.typedSync(), "typedSync");
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, backend, source, true).build(true).fresh()
    for (let i = 0; i < 100; i++) {
      assert.equal(e.probe(), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test(backend + ' checks open memory guards only at final guest shutdown', t => {
    const source = `
    import { beginNoAllocations, endNoAllocations, beginNoArrayClones, endNoArrayClones,
        beginNoStringClones, endNoStringClones } from "std/testing";
    import native fn shutdown(): void from "wasm/teyra.cabi" as "runtimeEnd";
    export native fn start(kind: int) {
        if kind == 1 { beginNoAllocations(); }
        if kind == 2 { beginNoStringClones(); }
        if kind == 3 { beginNoArrayClones(); }
    }
    export native fn finish(kind: int) {
        if kind == 1 { endNoAllocations(); }
        if kind == 2 { endNoStringClones(); }
        if kind == 3 { endNoArrayClones(); }
    }
    export native fn close() { unsafe shutdown(); }
    `
    const { fresh } = project(t, backend, source, true).build(true)
    for (const kind of [1, 2, 3]) {
      const bad = fresh()
      const good = fresh()
      bad.start(kind)
      good.start(kind)
      bad.start(kind)
      bad.finish(kind)
      assert.throws(() => bad.close(), WebAssembly.RuntimeError)
      good.finish(kind)
      good.close()
    }
  })

  test(backend + ' passes computed tuple lengths by value and preserves record field addresses', t => {
    const source = `
    import { liveAllocationCount } from "std/testing";
    struct Counts { length: int; count: int; }
    fn read(value: &int): int => value;
    fn bump(value: &mut int) { value += 1; }
    fn optional(item: Counts | null): int => item?.length ?? -1;
    fn tupleOptional(item: [string, int] | null): int => item?.length ?? -1;
    fn mixed(item: [string, int] | Counts): int => read(item.length);
    fn either(item: [] | [string, int]): int => read(item.length);
    fn choose(visits: &mut int): [string, int] {
        visits += 1;
        return ("side", visits);
    }
    export native fn dimensions(n: int): int {
        let text = "🌕";
        let items = [1, 2, 3];
        let fixed: int[4] = [1, 2, 3, 4];
        let sizes = new Counts { length: n, count: 5 };
        bump(sizes.length);
        bump(sizes.count);
        let empty: [] = ();
        let pair = ("tuple", 1);
        if read(empty.length) != 0 || read(pair.length) != 2 { return -1; }
        if read(text.length) != 2 || read(items.length) != 3 || read(fixed.length) != 4 { return -2; }
        if read(sizes.length) != n + 1 || read(sizes.count) != 6 { return -3; }
        if optional(sizes) != n + 1 || optional(null) != -1 { return -4; }
        if tupleOptional(("a", 1)) != 2 || tupleOptional(null) != -1 { return -5; }
        if mixed(new Counts { length: 13, count: 8 }) != 13 || mixed(("b", 1)) != 2 { return -6; }
        if either(()) != 0 || either(("c", 1)) != 2 { return -7; }
        let visits = 0;
        if read(choose(visits).length) != 2 || visits != 1 { return -8; }
        return 1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, backend, source, true).build(true).fresh()
    for (let i = 0; i < 1001; ++i) {
      assert.equal(e.dimensions(i), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test(backend + ' rejects references and writes to computed tuple lengths', t => {
    const { build, main, path } = project(t, backend,
      'export native fn probe(): int { let p = (1, 2); const r = &p.length; return r; }', true)
    build(true, /a reference needs stored source data/)
    assert.ok(!existsSync(path))
    writeFileSync(main, 'export native fn probe(): int { let p = (1, 2); p.length += 1; return p.length; }')
    build(true, /assignment requires a mutable variable, stored field or array element/)
    assert.ok(!existsSync(path))
  })
}

if (backends.includes('llvm')) {
  test('llvm drops deep Owned lists without allocations after clone, take and into', t => {
    const source = `
    import { owned, into, take, clone, ownedRefMut } from "std/memory";
    import { liveAllocationCount, beginNoAllocations, endNoAllocations } from "std/testing";
    struct Node { value: int; owns next: Owned<Node> | null = null; }
    export native fn probe(depth: int): int {
        {
            let head = owned(new Node { value: 0 });
            for(let i = 1; i < depth; i += 1) { head = owned(new Node { value: i, next: head }); }
            let copy = clone(head);
            const target = ownedRefMut(copy);
            target.value = -1;
            if head.value != depth - 1 || copy.value != -1 { return -1; }
            let detached = into(copy);
            const tail = take(detached.next);
            if detached.next != null || tail == null || tail.value != depth - 2 { return -2; }
            beginNoAllocations();
        }
        endNoAllocations();
        return 1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (const depth of [2, 10000]) {
      assert.equal(e.probe(depth), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm preserves proven immutable dynamic payload loans through copies, await and cancellation', t => {
    const source = `
    import { clone } from "std/memory";
    import { deferred, Future, hasPendingTasks, runReady, Poll } from "std/tasks";
    import { liveAllocationCount } from "std/testing";
    import { toString } from "std/text";
    interface Reader { get(): int; }
    struct ReadRef { value: &int; labels: string[]; }
    fn ReadRef.get(self: &Self): int => self.value + self.labels[0].length;
    fn reader(owner: &int): dyn Reader => new ReadRef { value: owner, labels: [toString(owner)] };
    async fn inspect(n: int, gate: Future<int>): int {
        let owner = n;
        const value = reader(owner);
        const saved: (dyn Reader)[] = [clone(value)];
        const extra = await gate;
        const result = saved[0].get() + value.get();
        owner = 19;
        return result + owner + extra;
    }
    fn pump(): int => match runReady(64) { Ok(n) => n, Err(_) => -1 };
    export native fn probe(n: int, cancel: int): int {
        const sender = deferred<int>();
        const job = inspect(n, sender.future());
        if pump() < 1 || pump() != 0 { return -1; }
        if cancel == 0 { sender.resolve(4); } else if !job.cancel() { return -2; }
        const _ = pump();
        if hasPendingTasks() { return -3; }
        return match job.poll() { Poll.Ready(result) => result, Poll.Cancelled => 1, Poll.Pending => -4 };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let i = 0; i < 1001; i++) {
      assert.equal(e.probe(i, i % 2), i % 2 ? 1 : 2 * (i + String(i).length) + 23)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm rejects invalid view lifetimes without publishing a stale guest', t => {
    const valid = 'export native fn probe(): int => 42;'
    const { main, path, build } = project(t, 'llvm', valid, true)
    const { bytes, fresh } = build(true)
    const published = statSync(path, { bigint: true }).mtimeNs
    assert.equal(fresh().probe(), 42)
    const cases = [
      [`
      interface Marker {}
      struct Exclusive { value: &mut int; }
      export native fn probe(): int {
          let owner = 12;
          const value: dyn Marker = new Exclusive { value: owner };
          return 0;
      }
      `, /exclusive reference/],
      [`
      import { read, share } from "std/memory";
      interface Reader { get(): int; }
      struct Ref { value: &int; }
      fn Ref.get(self: &Self): int => self.value;
      fn reader(owner: &int): dyn Reader => new Ref { value: owner };
      export native fn probe(): int {
          let owner = 12;
          const value = reader(owner);
          const saved = share([value]);
          return read(saved, values => values[0].get());
      }
      `, /borrowed storage cannot escape into a retaining operation/],
      [`
      interface Reader { get(): int; }
      struct Ref { value: &int; }
      fn Ref.get(self: &Self): int => self.value;
      fn reader(): dyn Reader { let owner = 12; return new Ref { value: owner }; }
      export native fn probe(): int => reader().get();
      `, /outlive its local owner/],
      [`
      interface Reader { get(): int; }
      struct Ref { value: &int; }
      fn Ref.get(self: &Self): int => self.value;
      fn reader(owner: &int): dyn Reader => new Ref { value: owner };
      export native fn probe(): int {
          let owner = 12;
          const value = reader(owner);
          owner = 19;
          return value.get();
      }
      `, /reference remains in use/],
      [`
      export native fn probe(): int {
          let text = "before";
          const view = new View { text: text };
          text = "after";
          return view.text.length;
      }
      `, /reference remains in use/],
      [`
      async fn count(): int {
          let text = "before";
          const view = new View { text: text };
          await sleep(0);
          text = "after";
          return view.text.length;
      }
      export native fn probe(): int { const job = count(); job.cancel(); return 0; }
      `, /reference remains in use/],
      [`
      fn leak(): View { const local = "private"; return new View { text: local }; }
      export native fn probe(): int => leak().text.length;
      `, /outlive its local owner/],
      [`
      fn leak(): fn(): int {
          const local = "private";
          const view = new View { text: local };
          return (): int => view.text.length;
      }
      export native fn probe(): int { const read = leak(); return read(); }
      `, /cannot capture reference-bearing snapshot storage/],
      [`
      fn leak(): fn(): int {
          let local = "private";
          const captured: &string = local;
          return (): int => captured.length;
      }
      export native fn probe(): int { const read = leak(); return read(); }
      `, /outlive its local owner/],
      [`
      fn replace(v: &mut View) { let local = "private"; v.text = local; }
      export native fn probe(): int { const text = "old"; let v = new View { text: text }; replace(v); return v.text.length; }
      `, /writeback would outlive/],
      [`
      export native fn probe(): int {
          let text = "before";
          let items: (&string)[] = [text];
          text = "after";
          return items[0].length;
      }
      `, /reference remains in use/],
    ]
    const header = 'import { sleep } from "std/tasks";\nstruct View { text: &string; }\n'
    for (const [source, reason] of cases) {
      writeFileSync(main, header + source)
      build(true, reason)
      assert.deepEqual(readFileSync(path), bytes)
      assert.equal(statSync(path, { bigint: true }).mtimeNs, published)
    }
    unlinkSync(path)
    build(true, cases.at(-1)[1])
    assert.equal(existsSync(path), false)
  })

  test('llvm keeps checked arrays and retargeted views live across await and cancellation', t => {
    const source = `
    import { Future, Poll, deferred, hasPendingTasks, runReady } from "std/tasks";
    import { liveAllocationCount } from "std/testing";
    import { toString } from "std/text";
    struct View<T> { target: &T; }
    struct Writer { handle: &mut View<string>; }
    fn view(text: &string): View<string> => new View<string> { target: text };
    fn retarget(writer: &mut Writer, value: &string) { writer.handle.target = value; }
    async fn inspect(n: int, gate: Future<int>): int {
        let older = "before" + toString(n);
        let younger = "after" + toString(n);
        let stored = view(older);
        const initial = stored.target.length;
        let writer = new Writer { handle: &mut stored };
        retarget(writer, younger);
        let items: (&string)[] = [stored.target];
        items.push(stored.target);
        const stop = await gate;
        if items[1] != younger || stored.target != younger { return -1; }
        const current = stored.target.length;
        younger = "free";
        return initial - current + stop + younger.length;
    }
    fn pump(): int => match runReady(64) { Ok(n) => n, Err(_) => -1 };
    export native fn probe(n: int, cancel: int): int {
        const gate = deferred<int>();
        const job = inspect(n, gate.future());
        if pump() < 1 || pump() != 0 { return -2; }
        if cancel == 0 { gate.resolve(37); } else if !job.cancel() { return -3; }
        const _ = pump();
        if hasPendingTasks() { return -4; }
        return match job.poll() { Poll.Ready(n) => n, Poll.Cancelled => 1, Poll.Pending => -5 };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let i = 0; i < 1001; i++) {
      assert.equal(e.probe(i, i % 2), i % 2 ? 1 : 42)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm preserves both words of signed and unsigned 128-bit map keys', t => {
    const source = `
    import { HashSeed, hash, hashBytes } from "std/hash";
    import { Map } from "std/maps";
    import { clone } from "std/memory";
    import { liveAllocationCount } from "std/testing";
    export native fn probe(high: u64, low: u64): int {
        const key = new HashSeed { k0: 1, k1: 2 };
        const value = (u128(high) << 64) | u128(low);
        let bytes: u8[] = [];
        for (let i = 0; i < 16; i += 1) { bytes.push(u8((value >> (8 * i)) & u128(255))); }
        if hash(value, key) != hashBytes(bytes, key) { return -1; }
        if hash<i128>(-1, key) != hash<u128>(340282366920938463463374607431768211455, key) { return -2; }
        let entries = Map<u128, i128>.makeSeeded(clone(key));
        const other = value ^ (u128(1) << 127);
        entries.set(value, -1);
        entries.set(other, -2);
        if (entries.get(value) ?? i128(0)) != i128(-1) || (entries.get(other) ?? i128(0)) != i128(-2) { return -3; }
        if !entries.delete(value) || entries.has(value) || !entries.has(other) { return -4; }
        return 1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (const high of [0n, 1n, -1n, 0x8000000000000000n]) {
      for (const low of [0n, 7n, 0x123456789abcdef0n, -1n]) {
        assert.equal(e.probe(high, low), 1)
        assert.equal(e.live(), 0n)
      }
    }
  })

  test('llvm owns literal enum projections and declares the intermediate union before widening', t => {
    const source = `
    import { clone } from "std/memory";
    import { liveAllocationCount } from "std/testing";
    enum Mixed { Number = 7, Word = "word", Yes = true }
    enum Text { First = "first", Last = "last" }
    fn take(value: int | bool | string | f64): int => match value {
        n: int => n, b: bool => b ? 1 : 0, s: string => s.length, _: f64 => -1
    };
    fn show<T>(value: &T): int => take(clone(value));
    fn read(value: &Mixed): int => show(value);
    fn one(value: &(Text.First | Text.Last)): string => value;
    export native fn probe(): int {
        let first = one(Text.First);
        const last = one(Text.Last);
        if first != "first" || last != "last" { return -1; }
        first[0] = "F";
        if first != "First" || one(Text.First) != "first" { return -2; }
        return read(Mixed.Number) + read(Mixed.Word) + read(Mixed.Yes);
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let i = 0; i < 1001; ++i) {
      assert.equal(e.probe(), 12)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm matches native clone accounting, detaches UTF-16 on mutation and recycles spilled headers', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_string_cow.te', import.meta.url), 'utf8')
    const cwd = mkdtempSync(join(tmpdir(), 'teyra-native-strings-'))
    t.after(() => rmSync(cwd, { recursive: true, force: true }))
    writeFileSync(join(cwd, 'main.te'), source + `
    fn main() {
        if probe() != 1 { panic("unexpected clone or allocation"); }
        if aliases(128) != 1 { panic("string aliases"); }
    }
    `)
    // The suite may select a Wasm-only Clang from WASI SDK. Keep this
    // reference run on the host's toolchain.
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
    delete env.TEYRA_CLANG
    const native = spawnSync(compiler, ['run', 'main.te', '--memory-check'], {
      cwd, env, encoding: 'utf8', timeout: 90000
    })
    assert.equal(native.status, 0, native.error?.message ?? native.stdout + native.stderr)
    const { fresh } = project(t, 'llvm', source, true).build(true)
    const e = fresh()
    assert.equal(e.probe(), 1)
    assert.equal(e.aliases(128), 1)
    const bytes = e.memory.buffer.byteLength
    for (let i = 0; i < 128; ++i) {
      for (const count of [1, 62, 63, 64, 65, 128]) assert.equal(e.aliases(count), 1)
      assert.equal(e.probe(), 1)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, bytes)
    assert.equal(fresh().probe(), 1)
  })

  test('llvm checks recursive array copies in the guest work queue and excludes literal creation from clone counts', t => {
    const source = `
    import { allocationCount, liveAllocationCount, stringCloneCount, arrayCloneCount,
        beginNoStringClones, endNoStringClones, beginNoArrayClones } from "std/testing";
    import { clone } from "std/memory";
    struct Tree { label: string; children: Tree[]; }
    export native fn total(): u64 => allocationCount();
    export native fn live(): u64 => liveAllocationCount();
    export native fn strings(): u64 => stringCloneCount();
    export native fn arrays(): u64 => arrayCloneCount();
    export native fn copyTree(deny: int): int {
        beginNoStringClones();
        const tree = new Tree { label: "root", children: [new Tree { label: "leaf", children: [] }] };
        endNoStringClones();
        if deny == 1 { beginNoArrayClones(); }
        let copy = clone(tree);
        copy.children[0].label = "changed";
        return copy.children[0].label.length - tree.children[0].label.length;
    }
    `
    const { fresh } = project(t, 'llvm', source, true).build(true)
    const e = fresh()
    assert.equal(e.copyTree(0), 3)
    assert.ok(e.total() > 0n)
    assert.equal(e.live(), 0n)
    assert.deepEqual([e.strings(), e.arrays()], [2n, 2n])
    assert.throws(() => fresh().copyTree(1), WebAssembly.RuntimeError)
  })

  test('llvm drops deep arrays and erased owners without growing a cleanup queue', t => {
    const source = `
    import { clone } from "std/memory";
    import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
    interface Tree {}
    struct Node { children: Node[1][]; value: string[2]; }
    struct Link { nodes: dyn Tree[]; }
    fn take<T>(value: &move T): T => value;
    fn next(child: &move dyn Tree): dyn Tree {
        let row = new Link { nodes: [] };
        row.nodes.pushMove(child);
        return row;
    }
    export native fn dropChain(depth: int): int {
        const before = liveAllocationCount();
        {
            let nodes: Node[1][] = [];
            let boxed: dyn Tree = new Link { nodes: [] };
            for (let i = 0; i < depth; i += 1) {
                let item: Node[1] = [new Node { children: take(nodes), value: ["a", "b"] }];
                nodes = [];
                nodes.pushMove(item);
                boxed = next(boxed);
            }
            const tree = clone(nodes);
            const other = clone(boxed);
            if tree[0][0].value[1] != "b" { return -1; }
            beginNoAllocations();
        }
        endNoAllocations();
        return liveAllocationCount() == before ? 1 : -2;
    }
    `
    const { fresh } = project(t, 'llvm', source, true).build(true)
    const e = fresh()
    for (const depth of [1, 7, 8, 9, 32, 512, 1024]) assert.equal(e.dropChain(depth), 1)
  })

  test('llvm releases 100000 shared cells through dynamic arrays without allocating', t => {
    const source = `
    import { share, downgrade, upgrade } from "std/memory";
    import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
    interface Value {}
    struct Node { next: dyn Value[]; values: int[]; }
    fn chain(count: int): Weak<Node> {
        let head = share(new Node { next: [], values: [0] });
        for (let i = 0; i < count; i += 1) { head = share(new Node { next: [head], values: [i] }); }
        let weak = downgrade(head);
        beginNoAllocations();
        return weak;
    }
    export native fn probe(count: int): int {
         const weak = chain(count);
         endNoAllocations();
         return upgrade(weak) == null ? 1 : -1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true, ['--wasm-primary-bytes', '33554432']).build(true).fresh()
    for (const count of [1, 100000, 100000]) {
      assert.equal(e.probe(count), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm drops a long acyclic chain of separately checked Shared payloads', t => {
    const links = Array.from({ length: 24 }, (_, i) =>
      `struct Link${i} { cell: Shared<${i ? 'Link' + (i - 1) : 'Leaf'}>; }`).join('\n')
    const values = Array.from({ length: 24 }, (_, i) =>
      `const layer${i} = share(new Link${i} { cell: ${i ? 'layer' + (i - 1) : 'leaf'} });`).join('\n')
    const source = `
    import { share, downgrade, upgrade } from "std/memory";
    import { liveAllocationCount } from "std/testing";
    struct Leaf { id: int; }
    ${links}
    fn chain(n: int): Weak<Leaf> {
        const leaf = share(new Leaf { id: n });
        const view = downgrade(leaf);
        ${values}
        if upgrade(view) == null { panic("chain dropped early"); }
        return view;
    }
    export native fn probe(n: int): int {
        const view = chain(n);
        return upgrade(view) == null ? n : -1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 250; ++i) {
      assert.equal(e.probe(i), i)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })

  test('llvm rejects a strong back edge through an array of optional Shared records', t => {
    const source = `
    import { share } from "std/memory";
    struct Row { boxes: Layout[]; }
    struct Layout { deferred: Shared<Row> | null; }
    export native fn probe(): int {
        const row = share(new Row { boxes: [] });
        return 1;
    }
    `
    const { build, path } = project(t, 'llvm', source, true)
    build(true, /unsupported owned storage in (?:Row|Layout)\. .*Shared.*Weak.*Owned/)
    assert.ok(!existsSync(path))
  })

  test('llvm keeps recursive strong storage rejected even with a weak parent field', t => {
    const source = `
    import { share } from "std/memory";
    struct Family { parent: Weak<Family> | null; children: Shared<Family>[]; }
    export native fn probe(): int {
        const parent = share(new Family { parent: null, children: [] });
        return 1;
    }
    `
    const { build, path } = project(t, 'llvm', source, true)
    build(true, /unsupported owned storage in Family\. .*Shared.*Weak.*Owned/)
    assert.ok(!existsSync(path))
  })

  test('llvm reuses disjoint guest record assembly temporaries across fallible statements', t => {
    const steps = Array.from({ length: 78 }, (_, i) =>
      `total += weight(packet(${i}, bad)?);`
    ).join('\n        ')
    const source = `
    import { liveAllocationCount } from "std/testing";
    import { toString } from "std/text";
    struct Packet { id: int; pad: int[12]; label: string; }
    fn packet(n: int, bad: int): Result<Packet, string> {
        if n == bad { return Err(toString(n)); }
        return Ok(new Packet {
            id: n, pad: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11], label: toString(n)
        });
    }
    fn weight(x: &Packet): int => x.label == toString(x.id) && x.pad[11] == 11 ? x.id : -50000;
    fn batch(bad: int): Result<int, string> {
        let total = 0;
        ${steps}
        return Ok(total);
    }
    export native fn probe(n: int): int => match batch(n) {
        Ok(v) => v, Err(e) => e == toString(n) ? -1 : -2
    };
    export native fn live(): u64 => liveAllocationCount();`
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (const n of [-1, 0, 1, 38, 77, 78, 0, -1]) {
      assert.equal(e.probe(n), n >= 0 && n < 78 ? -1 : 3003)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm reuses record assembly space for nested records larger than 1 KiB', t => {
    const steps = Array.from({ length: 10 }, (_, i) =>
      `total += read(new Wide { first: n + ${i}, row: clone(seed), end: new End { delta: ${i + 1} } });`
    ).join('\n        ')
    const source = `
    import { clone } from "std/memory";
    struct Row { values: int[130]; }
    struct End { delta: int; }
    struct Wide { first: int; row: Row; end: End; }
    fn read(value: Wide): int {
        return value.first + value.row.values[129] + value.end.delta;
    }
    export native fn probe(n: int): int {
        const seed = new Row { values: [${Array.from({ length: 130 }, (_, i) => i).join(', ')}] };
        let total = 0;
        ${steps}
        return total;
    }`
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (const n of [-8, 0, 19]) assert.equal(e.probe(n), 1390 + 10 * n)
  })

  test('llvm shares tag assembly storage across mutually exclusive returns and recursive propagation', t => {
    const branches = Array.from({ length: 48 }, (_, i) =>
      `if n == ${i} { return Err("case-${i}"); }`).join('\n        ')
    const source = `
    import { clone, read, write, share } from "std/memory";
    import { liveAllocationCount } from "std/testing";
    import { toString } from "std/text";
    struct Report { text: string; data: int[24]; }
    fn select(n: int): Result<Report, string> {
        ${branches}
        return Ok(new Report { text: "ready", data: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23] });
    }
    fn visit(n: int, depth: int, log: Shared<int>): Result<Report, string> {
        defer {
            const other = select(99);
            match other {
                Ok(report) => { write(log, value => { value += report.data[1]; }); },
                Err(_) => { panic("deferred return"); }
            }
        }
        if depth == 0 { return select(n); }
        let item = visit(n, depth - 1, clone(log))?;
        item.data[0] += depth;
        return Ok(item);
    }
    export native fn probe(n: int): int {
        const log = share(0);
        const result = visit(n, 3, clone(log));
        const after = select(47);
        if read(log, value => value) != 4 { return -1; }
        match after { Ok(_) => { return -2; }, Err(e) => { if e != "case-47" { return -3; } } }
        return match result {
            Ok(item) => (n >= 48 && item.text == "ready" && item.data[0] == 6 && item.data[23] == 23) ? 1 : -4,
            Err(e) => e == "case-" + toString(n) ? 1 : -5
        };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let i = 0; i < 1001; ++i) {
      assert.equal(e.probe(i % 51), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm reuses the result reader across checked propagation of large errors', t => {
    const calls = Array.from({ length: 24 }, (_, i) => `total += fetch(n, ${i})?;`).join('\n        ')
    const source = `
    import { liveAllocationCount } from "std/testing";
    struct Failure { label: string; data: int[24]; }
    fn fetch(n: int, step: int): Result<int, Failure> {
        if n == step { return Err(new Failure { label: "bad", data: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24] }); }
        return Ok(step + 1);
    }
    fn run(n: int): Result<int, Failure> {
        let total = 0;
        ${calls}
        return Ok(total);
    }
    export native fn probe(n: int): int {
        return match run(n) { Ok(value) => value, Err(e) => e.label == "bad" ? -e.data[23] : -1 };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let n = 0; n < 1001; ++n) {
      assert.equal(e.probe(n % 25), n % 25 === 24 ? 300 : -24)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm reaches the TOML depth limit with recursive aggregate results on the default stack', t => {
    const file = new URL('../../compiler/tests/fixtures/wasm/guest_toml_depth.te', import.meta.url)
    const source = readFileSync(file, 'utf8')
    const providers = { 'wasi:random/random@0.2.0': { 'get-random-u64': () => 521n } }
    for (const mvp of [true, false]) {
      const { fresh } = project(t, 'llvm', source, mvp).build(true, false, providers)
      const e = fresh()
      for (const run of [e.parseNested, e.suspended]) {
        for (const n of [32, 33, 200, -32, -33, -200, 0]) {
          assert.equal(run(n), Math.abs(n) <= 32 ? 1 : -32)
          assert.equal(e.live(), 0n)
        }
      }
    }
  })

  test('llvm snapshots owned results before other arguments, reentry, propagation and defer', t => {
    const source = `
    import { liveAllocationCount } from "std/testing";
    import { toString } from "std/text";
    import native fn nested(n: i32): i32 from "wasm/test" as "nested";
    struct Item { seq: int; text: string; values: int[]; id: u128; positions: int[5]; }

    fn item(index: &mut int, fail: int, depth: int): Result<Item, string> {
        index += 1;
        if index == fail { return Err("failed " + toString(index)); }
        if index == 4 && depth > 0 && int(unsafe nested(i32(depth - 1))) != 2 { return Err("reentry"); }
        return Ok(new Item {
            seq: index, text: "item " + toString(index), values: [index, index * 7],
            id: (u128(1) << 127) | u128(index), positions: [1, 2, 3, 4, index]
        });
    }

    fn collect(a: Item, b: Item, c: Item, d: Item): Result<Item, string> {
        if a.values[1] != 7 || b.text != "item 2" || c.id != ((u128(1) << 127) | u128(3)) ||
            c.positions[4] != 3 || d.seq != 4 { return Err("lost argument"); }
        return Ok(b);
    }

    fn exercise(depth: int, fail: int): Result<Item, string> {
        let seq = 0;
        defer {
            let cleanup = 6;
            match item(cleanup, 0, 0) {
                Ok(value) => { if value.values[0] != 7 { panic("bad cleanup"); } },
                Err(_) => { panic("unexpected failure"); }
            }
        }
        const result = collect(item(seq, fail, depth)?, item(seq, fail, depth)?,
            item(seq, fail, depth)?, item(seq, fail, depth)?)?;
        const later = item(seq, fail, depth)?;
        if later.seq != 5 { return Err("order"); }
        return Ok(result);
    }

    export native fn probe(depth: int, fail: int): int {
        return match exercise(depth, fail) {
            Ok(value) => value.text == "item 2" && value.values[1] == 14 ? value.seq : -1,
            Err(error) => error == "failed " + toString(fail) ? 100 + fail : -2
        };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    let active
    const imports = { test: { nested: n => active.probe(n, 0) } }
    const { fresh } = project(t, 'llvm', source, true).build(true, false, imports)
    const instances = [fresh(), fresh()]
    for (let i = 0; i < 1001; ++i) {
      active = instances[i % 2]
      const fail = i % 6
      assert.equal(active.probe(2, fail), fail === 0 ? 2 : 100 + fail)
      for (const e of instances) assert.equal(e.live(), 0n)
    }
  })

  test('llvm traps direct and indirect stack exhaustion before writing through a wrapped address', t => {
    const values = ['depth', ...Array.from({ length: 31 }, (_, i) => i + 1)].join(', ')
    const source = `
    import { share, readWith } from "std/memory";
    import { liveAllocationCount } from "std/testing";

    fn descend(depth: int): int {
        if depth == 0 { return 1; }
        const input: int[32] = [${values}];
        const cell = share(depth);
        return readWith(cell, input, (value, n) => descend(n[0] - 1) + n[value % 32]);
    }

    fn indirect(depth: int, next: fn(int): int): int {
        if depth == 0 { return 1; }
        const input: int[32] = [${values}];
        const cell = share(depth);
        return readWith(cell, input, (value, n) => next(n[0] - 1) + n[value % 32]);
    }

    fn again(depth: int): int => indirect(depth, again);
    export native fn probe(n: int, useCallback: bool): int => useCallback ? again(n) : descend(n);
    export native fn live(): u64 => liveAllocationCount();
    `
    const { fresh } = project(t, 'llvm', source, true, ['--wasm-stack', '32768']).build(true)
    for (const useCallback of [0, 1]) {
      const e = fresh()
      assert.equal(e.probe(8, useCallback), 37)
      assert.equal(e.live(), 0n)
      const reserved = new Uint8Array(e.memory.buffer, 0, 16384).slice()
      assert.throws(() => e.probe(5000, useCallback), { name: 'RuntimeError', message: /unreachable/ })
      assert.deepEqual(new Uint8Array(e.memory.buffer, 0, reserved.length), reserved)
    }

    // With optimization disabled the entry's two fixed buffers already
    // exceed the entire 1 KiB stack. Check the guard, not an OOB store.
    const wide = ['depth', ...Array.from({ length: 255 }, (_, i) => i + 1)].join(', ')
    const entry = `
    import { share, readWith } from "std/memory";
    export native fn blocked(depth: int): int {
        const input: int[256] = [${wide}];
        const cell = share(depth);
        return readWith(cell, input, (value, rows) => rows[value % 256]);
    }
    `
    const tiny = project(t, 'llvm', entry, true, ['--wasm-stack', '1024', '--wasm-opt', '0']).build(true)
    const e = tiny.fresh()
    const before = new Uint8Array(e.memory.buffer).slice()
    assert.throws(() => e.blocked(8), { name: 'RuntimeError', message: /unreachable/ })
    assert.deepEqual(new Uint8Array(e.memory.buffer), before)
  })

  test('llvm rejects a genuinely oversized stack frame and preserves the last good guest', t => {
    const { build, main, path } = project(t, 'llvm', 'export native fn probe(): int => 42;', true)
    const { bytes } = build(true)
    const stamp = statSync(path, { bigint: true }).mtimeNs
    const values = Array.from({ length: 1152 }, (_, i) => i).join(', ')
    writeFileSync(main, `
    export native fn probe(index: int): i64 {
        let values: i64[1152] = [${values}];
        values[index] += 1;
        return values[index];
    }
    `)
    const tooLarge = /wasm stack frame needs \d+ bytes of local storage before LLVM, exceeding 8192 bytes/
    build(true, tooLarge)
    assert.deepEqual(readFileSync(path), bytes)
    assert.equal(statSync(path, { bigint: true }).mtimeNs, stamp)
    unlinkSync(path)
    build(true, tooLarge)
    assert.ok(!existsSync(path))
  })

  test('llvm copies checked UTF-16 ranges and preserves owned code unit errors', t => {
    const source = `
    import { liveAllocationCount } from "std/testing";
    import { codeUnitAt, fromCodeUnits, slice } from "std/text";
    export native fn live(): u64 => liveAllocationCount();
    export native fn unit(start: int, end: int, index: int): int {
        let text = fromCodeUnits([u16(55296), u16(0), u16(56320), u16(65), u16(65535)]);
        const part = slice(text, start, end);
        text[0] = "x";
        return match codeUnitAt(part, index) {
            Ok(value) => value,
            Err(error) => error == "code unit index out of bounds" ? -1 : -2
        };
    }`
    const { fresh } = project(t, 'llvm', source, true).build(true)
    const e = fresh()
    const text = String.fromCharCode(0xd800, 0, 0xdc00, 65, 0xffff)
    const bytes = e.memory.buffer.byteLength
    for (let i = 0; i <= 1000; ++i) {
      const start = (i % 15) - 7
      const end = (Math.floor(i / 15) % 15) - 7
      const part = text.slice(start, end)
      for (const index of [-2147483648, -1, 0, 1, part.length - 1, part.length, 2147483647]) {
        assert.equal(e.unit(start, end, index), index < 0 || index >= part.length ? -1 : part.charCodeAt(index))
      }
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.unit(-2147483647, 2147483647, 4), 0xffff)
    assert.equal(e.live(), 0n)
    assert.equal(e.memory.buffer.byteLength, bytes)
    assert.throws(() => fresh().unit(-2147483648, 1, 0), WebAssembly.RuntimeError)
    assert.throws(() => fresh().unit(0, -2147483648, 0), WebAssembly.RuntimeError)
  })

  test('llvm scans four UTF-16 candidates per word and handles overlaps and tails on MVP', t => {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_text_search.te', import.meta.url)
    const source = 'import { liveAllocationCount } from "std/testing";\n' +
      readFileSync(fixture, 'utf8') + '\nexport native fn live(): u64 => liveAllocationCount();'
    const e = project(t, 'llvm', source, true).build(true).fresh()
    const corpus = String.fromCharCode(0, 0xd800, 0xffff, 0x8000, 0x7fff, 0xdc00, 1, 0).repeat(6)
    const methods = ['indexOf', 'lastIndexOf', 'startsWith', 'endsWith']
    for (let i = 0; i <= 1000; ++i) {
      const size = (i * 11) % 49
      const at = i % 8
      const length = i % 29
      const start = [-2147483648, 2147483647, -1, 0, 1, i % 47, size - length][i % 7]
      const text = corpus.slice(0, size)
      const pattern = corpus.slice(at, at + length)
      for (const [mode, method] of methods.entries()) {
        assert.equal(e.units(size, at, length, start, mode), Number(text[method](pattern, start)),
          JSON.stringify({ method, size, at, length, start }))
      }
      assert.equal(e.live(), 0n)
    }
    // After repeated matches on both ends, the two-way search must resume
    // at the next candidate, even when it overlaps the last rejected one.
    for (const size of [11, 127, 3072]) {
      for (const prefix of [0, 1, 2, 4, 33, 128]) {
        const left = 'a'.repeat(prefix)
        const text = 'a'.repeat(size) + 'b' + left
        const pattern = left + 'b' + left
        for (const [mode, method] of methods.entries()) {
          for (const start of [0, size - prefix, size - 4, text.length]) {
            let expected = 0
            for (let i = 0; i < 4; ++i) expected += Number(text[method](pattern, start + i))
            assert.equal(e.repeated(size, prefix, start, mode, 4), expected)
            assert.equal(e.live(), 0n)
          }
        }
      }
    }
  })

  test('llvm appends exact UTF-16 ranges into growing and reused core guest arrays', t => {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_text_append.te', import.meta.url)
    const source = readFileSync(fixture, 'utf8')
    const text = String.fromCharCode(65, 0, 55296, 65377, 56320, 65535, 0, 66)
    for (const mvp of [true, false]) {
      const { fresh } = project(t, 'llvm', source, mvp).build(true)
      const e = fresh()
      for (let start = 0; start <= text.length; ++start) {
        for (let end = start; end <= text.length; ++end) {
          const expected = 'prefix' + text.slice(start, end)
          for (let index = -1; index <= expected.length; ++index) {
            const want = index < 0 || index >= expected.length ? -1 : expected.charCodeAt(index)
            assert.equal(e.unit(start, end, index), want)
          }
          assert.equal(e.live(), 0n)
        }
      }
      for (const size of [0, 1, 2, 3, 7, 8, 9, 63, 64, 65, 4097]) {
        for (const count of [1, 4, 17]) {
          const at = size - 1 + ((count - 1) & 1)
          assert.equal(e.repeated(size, count), size ? text.charCodeAt(at % text.length) : 42)
          assert.equal(e.live(), 0n)
        }
      }
      for (const [start, end] of [[-1, 0], [2, 1], [8, 9], [9, 9], [0, -1],
        [-2147483648, -2147483648], [0, 2147483647]]) {
        assert.throws(() => fresh().unit(start, end, 0), WebAssembly.RuntimeError)
      }
    }
  })

  test('llvm replaces empty and single-unit UTF-16 patterns without disturbing owners', t => {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_text_replace.te', import.meta.url)
    const source = readFileSync(fixture, 'utf8')
    const corpus = String.fromCharCode(0, 55296, 56320, 65, 65535, 56320, 0, 55296, 65)
    const inserts = ['', 'A', 'xy', String.fromCharCode(56320, 0, 55296)]
    for (const mvp of [true, false]) {
      const { fresh } = project(t, 'llvm', source, mvp, ['--wasm-primary-bytes', '33554432']).build(true)
      const e = fresh()
      for (const copies of [0, 1, 3]) {
        for (const code of [-1, 0, 55296, 56320, 65, 65535, 88]) {
          const needle = code < 0 ? '' : String.fromCharCode(code)
          for (const [mode, replacement] of inserts.entries()) {
            const expected = corpus.repeat(copies).replaceAll(needle, replacement)
            for (let i = -1; i <= expected.length; ++i) {
              const want = i < 0 || i >= expected.length ? -1 : expected.charCodeAt(i)
              assert.equal(e.unit(code, mode, copies, i), want)
            }
            assert.equal(e.live(), 0n)
          }
        }
      }
      assert.equal(e.size(20, 0, 0), 0)
      assert.equal(e.size(4096, 2048, 0), 8388608)
      assert.equal(e.live(), 0n)
      for (const [width, gaps] of [[2049, 0], [2048, 1]]) {
        const limited = fresh()
        const bytes = limited.memory.buffer.byteLength
        assert.throws(() => limited.size(4096, width, gaps), WebAssembly.RuntimeError)
        assert.equal(limited.memory.buffer.byteLength, bytes)
      }
    }
  })

  test('llvm counts and encodes checked UTF-16 into independent eight-byte Wasm cells', t => {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_text_utf8.te', import.meta.url)
    const source = readFileSync(fixture, 'utf8')
    const encoder = new TextEncoder()
    const decoder = new TextDecoder('utf-8', { ignoreBOM: true })
    const units = [0, 127, 128, 2047, 2048, 55295, 55296, 56319, 56320, 57343, 57344, 65279, 65535]
    const inputs = [[], ...units.map(n => [n]), ...units.flatMap(a => units.map(b => [a, b])),
      [55296, 55296, 56320], [56320, 55296, 56320], [56319, 57343, 55296], [55296, 0, 56320]]
    for (const mvp of [true, false]) {
      const { fresh } = project(t, 'llvm', source, mvp, ['--wasm-primary-bytes', '134217728']).build(true)
      const e = fresh()
      for (const input of inputs) {
        const text = String.fromCharCode(...input)
        const bytes = encoder.encode(text)
        const valid = decoder.decode(bytes) === text
        const [a = -1, b = -1, c = -1] = input
        assert.equal(e.probe(a, b, c, 0, 0), valid ? bytes.length : -1)
        for (let i = -1; i <= bytes.length; ++i) {
          const want = i < 0 ? bytes.length : bytes[i] ?? -2
          assert.equal(e.probe(a, b, c, 1, i), valid ? want : -1)
          assert.equal(e.probe(a, b, c, 2, i), want)
        }
        assert.equal(e.live(), 0n)
      }
      // Include a surrogate pair straddling the edge of an ASCII group,
      // short tails, zero bytes, and a set high bit in every lane.
      for (let before = 0; before <= 8; ++before) {
        for (const [a, b] of [[0, 127], [128, 255], [2048, 0], [55296, 56320], [55296, 65], [66, 56320]]) {
          const after = 8 - before % 5
          const text = 'abcdefgh'.slice(0, before) + String.fromCharCode(a, b) + 'PQRSTUVW'.slice(0, after)
          const bytes = encoder.encode(text)
          const valid = decoder.decode(bytes) === text
          const probe = (mode, index) => e.lane(before, a, b, after, mode, index)
          assert.equal(probe(0, 0), valid ? bytes.length : -1)
          for (let i = -1; i <= bytes.length; ++i) {
            const want = i < 0 ? bytes.length : bytes[i] ?? -2
            assert.equal(probe(1, i), valid ? want : -1)
            assert.equal(probe(2, i), want)
          }
          assert.equal(e.live(), 0n)
        }
      }
      assert.equal(e.independent(), 1)
      assert.equal(e.live(), 0n)
      if (mvp) {
        assert.equal(e.large(2796203, 0), 8388609)
        assert.equal(e.live(), 0n)
        assert.throws(() => e.large(2796203, 1), WebAssembly.RuntimeError)
      }
    }
  })

  test('llvm shares only direct calls across aliases and preserves callback tables and host boundaries', t => {
    const source = `
    import { direct as first, indirect as left } from "./left";
    import { direct as second, indirect as right } from "./right";
    import { liveAllocationCount } from "std/testing";
    import native fn low(n: i32): i32 from "wasm/probe" as "low";
    import native fn high(n: i32): i32 from "wasm/probe" as "high";

    fn chooseLow(n: i32): i32 => unsafe low(n);
    fn chooseHigh(n: i32): i32 => unsafe high(n);
    export native fn addLeft(n: i32): i32 => n + 1;
    export native fn addRight(n: i32): i32 => n + 1;
    export native fn probe(n: i32): i32 {
        const actions: (fn(i32): i32)[] = [left, right, chooseLow, chooseHigh];
        let result = first(n) + second(n);
        for (const action of actions) { result += action(n); }
        return result;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const { main, build } = project(t, 'llvm', source, true)
    const cwd = dirname(main)
    const library = `
    export fn direct(n: i32): i32 => n + 1;
    export fn indirect(n: i32): i32 => n + 1;
    `
    for (const mod of ['left', 'right']) writeFileSync(join(cwd, mod + '.te'), library)
    const trace = []
    const providers = { probe: {
      low(n) { trace.push('low'); return n + 3 },
      high(n) { trace.push('high'); return n + 7 }
    } }
    const { fresh } = build(true, false, providers)
    const e = fresh()
    for (let i = 0; i < 1001; i++) {
      assert.equal(e.addLeft(i), i + 1)
      assert.equal(e.addRight(i), i + 1)
      assert.equal(e.probe(i), 6 * i + 14)
      assert.deepEqual(trace.splice(0), ['low', 'high'])
      assert.equal(e.live(), 0n)
    }
    const cache = join(cwd, '.teyra', 'build')
    const entry = readFileSync(join(cache, '.last-recipe-entry'), 'utf8').trim()
    const ir = readFileSync(join(cache, entry, 'native', 'program.ll'), 'utf8')
    const symbols = [...ir.matchAll(/^define [^@\n]+@vf_([0-9a-f]+)\(/gmi)]
      .map(([, hex]) => Buffer.from(hex, 'hex').toString().split('@specialization:')[0].split(':').at(-1))
    for (const name of ['addLeft', 'addRight', 'chooseLow', 'chooseHigh']) assert.ok(symbols.includes(name))
    assert.equal(symbols.filter(name => name === 'indirect').length, 2)
    assert.equal(symbols.filter(name => name === 'direct').length, 1)
  })

  test('llvm checks cached core IR and keeps standalone closure objects separate', t => {
    const fixture = new URL('../../compiler/tests/fixtures/build01/mobile_library.te', import.meta.url)
    // Include checked leaf functions of different lengths. Stripping the
    // locations before selecting guards could turn a long body into a
    // short one and change whether it gets an entry check.
    const leaves = [12, 18, 24].map(n => `
      export native fn add${n}(value: int): int {
          let total = 0;
          ${'total += value;\n'.repeat(n)}
          return total;
      }
    `)
    const source = readFileSync(fixture, 'utf8') + leaves.join('\n')
    const { main, path } = project(t, 'llvm', source, true)
    const cwd = dirname(main)
    const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
    delete env.TEYRA_CACHE
    const run = (command, output, ...flags) => {
      const p = spawnSync(compiler, [command, 'main.te', '--lib', '--target', 'wasm32-unknown-unknown',
        '--wasm-backend', 'llvm', '--wasm-features', 'none', ...flags, '-o', output], { cwd, env, encoding: 'utf8', timeout: 90000 })
      assert.equal(p.status, 0, p.error?.message ?? p.stdout + p.stderr)
      return p.stderr
    }
    const build = (...flags) => {
      const log = run('build', 'guest.wasm', ...flags)
      const module = new WebAssembly.Module(readFileSync(path))
      assert.deepEqual(WebAssembly.Module.imports(module), [])
      const e = new WebAssembly.Instance(module).exports
      assert.equal(e.mobile_increment(7), 8)
      for (const n of [12, 18, 24]) assert.equal(e['add' + n](3), n * 3)
      return log
    }
    const cache = join(cwd, '.teyra', 'build')
    const entry = () => join(cache, readFileSync(join(cache, '.last-recipe-entry'), 'utf8').trim())
    const receipt = 'teyra-native-link-receipt-1\n'
    assert.match(build('--prod'), /built /)
    const linked = entry()
    const program = join(linked, 'native', 'program.ll')
    assert.ok(readFileSync(join(linked, 'native-object'), 'utf8').startsWith(receipt))
    const ir = readFileSync(program, 'utf8')
    assert.match(ir, /__teyra_closure_drop/)
    assert.doesNotMatch(ir, /!dbg |!llvm\.dbg\.cu|call void @llvm\.dbg\./)
    assert.equal(WebAssembly.Module.customSections(new WebAssembly.Module(readFileSync(path)), '.debug_info').length, 0)
    assert.match(build('--prod'), /cached /)
    assert.match(build(), /built /)
    const debug = readFileSync(join(entry(), 'native', 'program.ll'), 'utf8')
    assert.match(debug, /!DILocation\(/)
    const withoutDebug = debug
      .replace(/^  call void @llvm\.dbg\.declare\([^\n]*\n/gm, '')
      .replace(/, !dbg !\d+$/gm, '')
      .replace(/ !dbg !\d+ \{$/gm, ' {')
      .replace(/^!(?:llvm\.(?:dbg\.cu|module\.flags)|(?!4 )\d+) = [^\n]*\n/gm, '')
    assert.equal(ir, withoutDebug)
    assert.equal(WebAssembly.Module.customSections(new WebAssembly.Module(readFileSync(path)), '.debug_info').length, 1)
    assert.match(build(), /cached /)
    run('emit-ir', 'standalone.ll')
    const separate = readFileSync(join(cwd, 'standalone.ll'), 'utf8')
    assert.doesNotMatch(separate, /__teyra_closure_drop/)
    assert.match(separate, /!DILocation\(/)
    assert.match(separate, /vobj_drop_/)
    assert.match(build('--dev'), /built /)
    const published = entry()
    assert.notEqual(published, linked)
    assert.match(readFileSync(join(published, 'native-object'), 'utf8'), /^teyra-native-object-1\n/)
    assert.equal(readFileSync(join(published, 'native', 'program.ll'), 'utf8'), separate)
    assert.match(build('--dev'), /cached /)
    assert.match(build('--prod'), /cached /)
    writeFileSync(program, ir + '; changed\n')
    assert.match(build('--prod'), /built /)
    assert.equal(readFileSync(join(entry(), 'native', 'program.ll'), 'utf8'), ir)
    assert.match(build('--prod'), /cached /)
    assert.match(build('--prod', '--memory-check'), /built /)
    const checked = join(entry(), 'native', 'program.ll')
    const instrumented = readFileSync(checked, 'utf8')
    assert.notEqual(instrumented, ir)
    assert.doesNotMatch(instrumented, /!dbg |!llvm\.dbg\.cu|call void @llvm\.dbg\./)
    assert.match(build('--prod', '--memory-check'), /cached /)
    writeFileSync(checked, ir)
    assert.match(build('--prod', '--memory-check'), /built /)
    assert.equal(readFileSync(join(entry(), 'native', 'program.ll'), 'utf8'), instrumented)
  })

  test('llvm validates and decodes checked UTF-8 including maximal invalid prefixes', t => {
    const fixture = new URL('../../compiler/tests/fixtures/wasm/guest_text_decode.te', import.meta.url)
    const source = readFileSync(fixture, 'utf8')
    const strict = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true })
    const lossy = new TextDecoder('utf-8', { ignoreBOM: true })
    const inputs = [[], ...Array.from({ length: 256 }, (_, b) => [b]),
      [0, 127, 1, 65], [194, 128], [223, 191], [192, 128], [193, 190], [224, 159, 128],
      [224, 160, 128], [237, 159, 191], [237, 160, 128], [239, 187, 191], [239, 191, 191],
      [240, 143, 191, 191], [240, 144, 128, 128], [244, 143, 191, 191], [244, 144, 128, 128],
      [245, 128, 128, 128], [225, 128], [225, 65], [225, 128, 65], [240, 144, 128],
      [240, 144, 65], [240, 144, 128, 65], [225, 128, 194, 128], [239, 191, 189]]
    for (const mvp of [true, false]) {
      const e = project(t, 'llvm', source, mvp).build(true).fresh()
      for (const input of inputs) {
        for (const prefix of input.length === 1 ? [0] : [0, 1, 3, 4, 5]) {
          const bytes = Uint8Array.from([...Array.from({ length: prefix }, (_, k) => 65 + k), ...input])
          let valid = true
          try { strict.decode(bytes) } catch { valid = false }
          const expected = lossy.decode(bytes)
          const [a = -1, b = -1, c = -1, d = -1] = input
          const probe = (mode, index) => e.probe(a, b, c, d, prefix, mode, index)
          assert.equal(probe(0, 0), Number(valid))
          for (let i = -1; i <= expected.length; ++i) {
            const value = i < 0 ? expected.length : i === expected.length ? -2 : expected.charCodeAt(i)
            assert.equal(probe(1, i), valid ? value : -1)
            assert.equal(probe(2, i), value)
          }
          assert.equal(e.live(), 0n)
        }
      }
      assert.equal(e.independent(), 1)
      assert.equal(e.live(), 0n)
    }
  })

  test('llvm respects replacements of the text and internal unit reader modules', t => {
    const root = mkdtempSync(join(tmpdir(), 'teyra-check-text-'))
    t.after(() => rmSync(root, { recursive: true, force: true }))
    const std = join(root, 'std')
    cpSync(new URL('../../std', import.meta.url), std, {
      recursive: true, filter: path => !['.teyra', 'dist'].includes(basename(path))
    })
    const source = `
    import { TextBuilder, codeUnitAt, replaceAll, slice, utf8, utf8Length, fromUtf8, isValidUtf8 } from "std/text";
    export native fn decoded(): int {
        const bytes: u8[] = [65];
        const length = match fromUtf8(bytes) { Ok(text) => text.length, Err(_) => -1 };
        return length * 10 + (isValidUtf8(bytes) ? 1 : 0);
    }
    export native fn encoded(): int {
        const length = match utf8Length("A") { Ok(n) => n, Err(_) => -1 };
        return match utf8("A") {
            Ok(bytes) => bytes.length * 1000 + length * 100 + int(bytes[0]),
            Err(_) => -1
        };
    }
    export native fn replaced(): int => replaceAll("a", "a", "b").length;
    export native fn append(): int {
        let result = TextBuilder.make();
        result.appendRange("abc", 0, 1);
        return match codeUnitAt("!" + result.finish(), 1) { Ok(n) => n, Err(_) => -1 };
    }
    export native fn probe(): int {
        const s = slice("abc", 1, 2);
        return match codeUnitAt(s, 0) { Ok(n) => n + 1000 * s.length, Err(_) => -1 };
    }
    export native fn matches(): int {
        const s = "abc";
        return (s.indexOf("b", 0) + 1) * 1000 + (s.lastIndexOf("b", 1) + 1) * 100
            + (s.startsWith("b", 0) ? 10 : 0) + (s.endsWith("b", 1) ? 1 : 0);
    }`
    const { build } = project(t, 'llvm', source, true, [], std)
    const run = () => {
      const e = build(true).fresh()
      return [e.probe(), e.matches(), e.append(), e.replaced(), e.encoded(), e.decoded()]
    }
    assert.deepEqual(run(), [1098, 2200, 97, 1, 1165, 11])
    const path = join(std, 'text', 'index.te')
    const text = readFileSync(path, 'utf8')
    writeFileSync(path, text
      .replace('fn _fromUtf8(bytes:&u8[],lossy:bool):Result<string,string>{',
        '$& if bytes.length == 1 { return Ok("changed"); }')
      .replace('fn isValidUtf8(bytes: &u8[]): bool {',
        '$& if bytes.length == 1 { return false; }')
      .replace('fn _utf8(text:&string,lossy:bool):Result<u8[],string>{',
        '$& if text.length == 1 { return Ok([u8(1), u8(2)]); }')
      .replace('fn utf8Length(text: &string): Result<int, string> {',
        '$& if text.length == 1 { return Ok(4); }')
      .replace('fn _replaceUnits(text: &string, needle: &string, replacement: &string, first: int): string {',
        '$& if first == 0 { return "changed"; }')
      .replace('fn _unit(text:&string,index:int):int {', '$& if index==0{return 91;}')
      .replace('const first=_sliceIndex(start,text.length);', 'if start==1{return "xy";}const first=_sliceIndex(start,text.length);')
      .replace('=> codeUnit(text,index);', '{if index==0{return Ok(91);}return codeUnit(text,index);}'))
    assert.deepEqual(run(), [2091, 1111, 91, 7, 2401, 70])
    writeFileSync(path, text)
    const reader = join(std, 'internal', 'text_access.te')
    writeFileSync(reader, readFileSync(reader, 'utf8').replace('=>textCodeUnitPrimitive(text,index);',
      '{if index==0{return Ok(92);}return textCodeUnitPrimitive(text,index);}'))
    assert.deepEqual(run(), [1092, 1111, 92, 1, 1192, 11])
  })

  test('llvm drains nested property ownership walks on errors, cancellation and completion', t => {
    const properties = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_properties.te', import.meta.url), 'utf8')
    const source = `
    import { liveAllocationCount } from "std/testing";
    ${properties}
    export native fn live(): u64 => liveAllocationCount();
    export native fn initialize() { reset(); readPath = u64(0); writePath = u64(0); }
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    // Initialize all five persistent globals before creating any nested values.
    e.initialize()
    const baseline = e.live()
    assert.equal(e.deepProjection(), 7)
    assert.equal(e.live(), baseline)
    for (let i = 0; i <= 1000; ++i) {
      assert.equal(e.projection(), 42)
      assert.equal(e.savedHandle(), 1103)
      assert.equal(e.early(), 3)
      assert.equal(e.live(), baseline)
      assert.equal(e.suspend(true), 3)
      assert.equal(e.live(), baseline)
      assert.equal(e.suspend(false), 13)
      assert.equal(e.live(), baseline)
    }
  })

  test('llvm preserves zero-size fixed values across async, shared and erased storage', t => {
    const source = `
    import { liveAllocationCount } from "std/testing";
    import { share, read } from "std/memory";
    import { isType, tryCast } from "std/types";
    import { Future, Poll, runReady, hasPendingTasks } from "std/tasks";
    struct Empty {}
    interface Sized { readonly length: int; }
    async fn echo<T>(value: &move T): T {
        await Future<null>.ready(null);
        return value;
    }
    async fn sample(): int {
        let empty: string[0] = [];
        const result = await echo(empty);
        let records: Empty[2] = [new Empty {}, new Empty {}];
        const items = await echo(records);
        let matrix: int[0][2] = [[], []];
        if items.length != 2 || matrix[1].length != 0 { return -1; }
        const operation = async () => result.length;
        const step = await operation();
        const erased: dyn Sized = result;
        if !isType<string[0]>(erased) || isType<int[0]>(erased) { return -2; }
        const cell = share<string[0]>([]);
        const size = read(cell, values => values.length);
        return match tryCast<string[0]>(erased) {
            Ok(values) => items.length + values.length + size + step,
            Err(_) => -3
        };
    }
    export native fn probe(): int {
        const job = sample();
        const _ = runReady(128);
        if hasPendingTasks() { return -4; }
        return match job.poll() { Poll.Ready(value) => value, _ => -5 };
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'llvm', source, true).build(true).fresh()
    for (let i = 0; i < 1001; i++) {
      assert.equal(e.probe(), 2)
      assert.equal(e.live(), 0n)
    }
  })
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct keeps borrowed dyn views in registers until escape ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_dynamic_views.te', import.meta.url), 'utf8')
      const { fresh } = project(t, 'direct', source, mvp).build(true)
      const e = fresh()
      const initial = e.memory.buffer.byteLength
      for (let i = 0; i < 1000; ++i) {
        assert.equal(e.runCase(i % 8), 1)
        assert.equal(e.suspend(i % 2), i % 2 ? 0 : 42)
      }
      assert.equal(e.memory.buffer.byteLength, initial)
      // An owned copy of the view escapes the call and must be counted.
      assert.throws(() => fresh().mustAllocate(), WebAssembly.RuntimeError)
    })
  }
}

for (const backend of backends) {
  for (const mvp of [true, false]) {
    test(backend + ' weakens predicate callbacks and keeps exact descriptors ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_predicates.te', import.meta.url), 'utf8')
      const { fresh } = project(t, backend, source, mvp).build(true)
      const e = fresh()
      const initial = e.memory.buffer.byteLength
      for (let i = 0; i < 1000; ++i) assert.equal(e.runCase(i % 2), 1)
      assert.equal(e.memory.buffer.byteLength, initial)
    })
  }
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct reuses reservations and clears shared buffers without copying ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_reserve.te', import.meta.url), 'utf8')
      const { fresh } = project(t, 'direct', source, mvp).build(true)
      const e = fresh()
      const initial = e.memory.buffer.byteLength
      for (let i = 0; i < 1000; ++i) assert.equal(e.runCase(), 1)
      assert.equal(e.memory.buffer.byteLength, initial)
      assert.ok(e.reserve(12) >= 12)
      assert.throws(() => fresh().reserve(-1), WebAssembly.RuntimeError)
      // A later indexed write still needs its own copy of a live snapshot.
      assert.throws(() => fresh().copyOnWrite(), WebAssembly.RuntimeError)
    })
  }
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct reuses read views and weak promotions while preserving overlapping views ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_view_frames.te', import.meta.url), 'utf8')
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      const size = e.memory.buffer.byteLength
      for (let i = 0; i < 2000; ++i) {
        assert.equal(e.runCase(i), 1)
        assert.equal(e.live(), 0n)
      }
      assert.equal(e.memory.buffer.byteLength, size)
    })
  }
}

for (const backend of backends) {
  for (const mvp of [true, false]) {
    test(backend + ' keeps mutable references across fields and calls ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_exclusive_refs.te', import.meta.url), 'utf8')
      const e = project(t, backend, source, mvp).build(true).fresh()
      const size = e.memory.buffer.byteLength
      for (let i = 0; i < 2000; ++i) {
        assert.equal(e.runCase(i), 1)
        assert.equal(e.live(), 0n)
      }
      assert.equal(e.memory.buffer.byteLength, size)
    })
  }
}

for (const backend of backends) {
  test(backend + ' detaches an owned payload before writing through its mutable view', t => {
    const source = `
    import { clone, owned, ownedRefMut } from "std/memory";
    import { liveAllocationCount } from "std/testing";
    export native fn runCase(n: int): int {
        let box = owned([n]);
        const backup = clone(box);
        const b = ownedRefMut(box);
        b[0] += 9;
        if backup[0] != n || box[0] != n + 9 { return -1; }
        return 1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, backend, source, true).build(true).fresh()
    for (let i = 0; i < 1000; ++i) {
      assert.equal(e.runCase(i), 1)
      assert.equal(e.live(), 0n)
    }
  })
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct returns managed slots after recursive spills, early exits and cancellation ' + (mvp ? 'MVP' : 'default'), t => {
      const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_managed_frames.te', import.meta.url), 'utf8')
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      assert.equal(e.repeated(1000), 16000)
      assert.equal(e.recursive(0), 1)
      assert.equal(e.total(), 0n)
      // 256 simultaneous results, each containing a two-word record.
      assert.equal(e.recursive(255), 32896)
      const spills = e.total()
      assert.ok(spills > 0n)
      assert.equal(e.live(), 0n)
      assert.equal(e.recursive(255), 32896)
      assert.equal(e.total(), 2n * spills)
      const size = e.memory.buffer.byteLength
      for (let i = 0; i < 8; ++i) {
        assert.equal(e.install(), 1)
        const live = e.live()
        assert.ok(live > 0n)
        assert.equal(e.taskLoop(100), 8900)
        assert.equal(e.recursive(255), 32896)
        assert.equal(e.live(), live)
        assert.equal(e.clear(), 1)
        assert.equal(e.live(), 0n)
      }
      assert.equal(e.memory.buffer.byteLength, size)
    })
  }
}

for (const backend of backends) {
  test(backend + ' reuses mutable call slots in each running coroutine on MVP', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_mutable_calls.te', import.meta.url), 'utf8')
    const e = project(t, backend, source, true).build(true).fresh()
    const live = e.live()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 200; ++i) {
      assert.equal(e.probe(0), 289)
      assert.equal(e.probe(1), 148)
      assert.equal(e.probe(2), 148)
      assert.equal(e.live(), live)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

for (const backend of backends) {
  test(backend + ' keeps managed addresses live across suspended loans and nested match bindings', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_address_slots.te', import.meta.url), 'utf8')
    const e = project(t, backend, source, true).build(true).fresh()
    const live = e.live()
    // Keep more cells live than can fit even in an otherwise empty static budget.
    assert.equal(e.recursive(575), 4032)
    if (backend === 'direct') {
      const spills = e.total()
      assert.ok(spills > 0n)
      assert.equal(e.recursive(0), 7)
      assert.equal(e.total(), spills)
      assert.equal(e.recursive(575), 4032)
      assert.equal(e.total(), 2n * spills)
    }
    assert.equal(e.live(), live)
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 200; ++i) {
      assert.equal(e.probe(0), 1006)
      assert.equal(e.probe(1), 647)
      assert.equal(e.probe(2), 359)
      assert.equal(e.live(), live)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

for (const backend of backends) {
  test(backend + ' keeps optional branches, enum payloads and destructured results through suspension', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_checked_tags.te', import.meta.url), 'utf8')
    const e = project(t, backend, source, true).build(true).fresh()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 100; ++i) {
      for (const [mode, result] of [29, 18, 35, 0, 0, 0].entries()) {
        assert.equal(e.probe(mode), result)
        assert.equal(e.live(), 0n)
      }
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

if (backends.includes('direct')) {
  test('direct keeps independent UTF-16 indexed strings through slot reuse and copy-on-write', t => {
    const source = String.raw`
    import { clone } from "std/memory";
    import { codeUnitAt } from "std/text";
    import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";

    fn at(text: &string, index: int): string | null => text[index];
    fn code(text: &string): int => match codeUnitAt(text, 0) { Ok(n) => n, Err(_) => -2 };

    export native fn probe(index: int): int {
        const text = "a🪐\0\uD800";
        beginNoAllocations();
        let piece = at(text, index) ?? "";
        const first = code(piece);
        endNoAllocations();
        const second = at(text, 3) ?? "x";
        if code(second) != 0 || code(piece) != first { return -4; }
        if piece.length > 0 {
            const old = clone(piece);
            piece[0] = "x";
            if code(old) != first || code(piece) != 120 { return -5; }
        }
        return first;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'direct', source, true).build(true).fresh()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 200; ++i) {
      for (const [index, unit] of [-2, 97, 55358, 56976, 0, 55296, -2].entries()) {
        assert.equal(e.probe(index - 1), unit)
        assert.equal(e.live(), 0n)
      }
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

for (const backend of backends) {
  test(backend + ' preserves exact native descriptors and optional union elements across await', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_descriptor_values.te', import.meta.url), 'utf8')
    const e = project(t, backend, source, true).build(true).fresh()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 200; ++i) {
      assert.equal(e.probe(0), 3)
      assert.equal(e.probe(1), 11)
      assert.equal(e.probe(2), 17)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

if (backends.includes('direct')) {
  test('direct detaches mutable field and argument arrays from immutable entity metadata', t => {
    const source = `
    import { nativeType } from "std/types";
    import { entitySchema } from "std/orm/checked_metadata";
    import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
    entity Message<T> { key: T; private title: string; }

    export native fn probe(n: int): int {
        beginNoAllocations();
        const schema = entitySchema<Message<int[]>>();
        let fields = schema.fields();
        let args = schema.genericArguments();
        const keyType = nativeType<int[]>();
        const titleType = nativeType<string>();
        const valid = fields.length == 2 && args.length == 1 && args[0].sameType(keyType)
            && fields[0].name == "key" && fields[0].nativeType.sameType(keyType)
            && fields[1].name == "title" && fields[1].private && fields[1].nativeType.sameType(titleType);
        endNoAllocations();
        if !valid { return -1; }
        fields[1].name = "local";
        fields[0].nativeType = titleType;
        args[0] = nativeType<bool>();
        if fields[1].name != "local" || !fields[0].nativeType.sameType(nativeType<string>())
            || !args[0].sameType(nativeType<bool>()) { return -2; }
        const original = schema.fields();
        if original[1].name != "title" || !original[0].nativeType.sameType(keyType)
            || !schema.genericArguments()[0].sameType(keyType) { return -3; }
        return n + 1;
    }
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'direct', source, true).build(true).fresh()
    for (let i = 0; i < 500; ++i) {
      assert.equal(e.probe(i), i + 1)
      assert.equal(e.live(), 0n)
    }
  })
}

if (backends.includes('direct')) {
  test('direct falls back to owned descriptors when a required literal fills static memory', t => {
    // Leave room for the UTF-16 name of int, too little for its metadata record.
    const size = (1048576 - 8 - 24 - 48) / 2
    const source = `
    import { nativeType } from "std/types";
    import { allocationCount, liveAllocationCount } from "std/testing";
    export native fn probe(): int {
        const text = "${'x'.repeat(size)}";
        const first = nativeType<int>();
        return first.sameType(nativeType<int>()) ? text.length : -1;
    }
    export native fn total(): u64 => allocationCount();
    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'direct', source, true, ['--wasm-primary-bytes', '2097152']).build(true).fresh()
    for (let i = 0; i < 8; ++i) {
      const before = e.total()
      assert.equal(e.probe(), size)
      assert.ok(e.total() > before)
      assert.equal(e.live(), 0n)
    }
  })
}

if (backends.includes('direct')) {
  test('direct retires small closures and private records after suspension, cancellation and fallback', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_capture_frames.te', import.meta.url), 'utf8')
    const e = project(t, 'direct', source, true).build(true).fresh()
    assert.equal(e.pressure(1), 0)
    // All callbacks remain live at once. Each owns its own mixed record.
    const spills = e.pressure(580)
    assert.ok(spills > 0 && spills < 1160)
    assert.equal(e.live(), 0n)
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 100; ++i) {
      assert.equal(e.probe(i), 3 * i + 13 + String(i).length)
      assert.equal(e.probe(-1), -1)
      assert.equal(e.live(), 0n)
      assert.equal(e.pressure(1), 0)
      assert.equal(e.pressure(580), spills)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

for (const backend of backends) {
  test(backend + ' releases queued tasks and hooks on early cancellation and nested finish', t => {
    const source = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_task_frames.te', import.meta.url), 'utf8')
    const e = project(t, backend, source, true).build(true).fresh()
    const single = e.pressure(1)
    assert.ok(single > 0)
    assert.equal(e.live(), 0n)
    const full = e.pressure(580)
    assert.ok(full > 0)
    if (backend === 'direct') assert.ok(full > single * 580)
    assert.equal(e.live(), 0n)
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 8; ++i) {
      assert.equal(e.probe(0), 3)
      assert.equal(e.probe(1), 3)
      assert.equal(e.live(), 0n)
      assert.equal(e.pressure(1), single)
      assert.equal(e.pressure(580), full)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}

if (backends.includes('direct')) {
  test('direct clears previous packed children when a later initializer fails', t => {
    const source = `
    import { beginNoAllocations, endNoAllocations, liveAllocationCount } from "std/testing";
    struct Full { private a: string; b: string; c: string; d: string; }
    struct Packet { private a: string; b: string; n: int; }

    fn full(a: string, b: string, c: string, d: string): int {
        beginNoAllocations();
        const p = new Full { a, b, c, d };
        endNoAllocations();
        return p.a.length + p.b.length + p.c.length + p.d.length;
    }

    fn text(s: string, ok: bool): Result<string, string> => ok ? Ok(s) : Err("missing");

    fn build(a: string, b: string, n: int): Result<Packet, string> {
        return Ok(new Packet { a, b: text(b, n >= 0)?, n });
    }

    export native fn probe(n: int): int {
        const k = full(n.toString(), n.toString(), n.toString(), n.toString());
        const a = n.toString();
        const b = n.toString();
        beginNoAllocations();
        const result = build(a, b, n);
        endNoAllocations();
        return match result {
            Ok(p) => p.n + p.a.length + p.b.length + k,
            Err(reason) => k - reason.length
        };
    }

    export native fn live(): u64 => liveAllocationCount();
    `
    const e = project(t, 'direct', source, true).build(true).fresh()
    const size = e.memory.buffer.byteLength
    for (let i = 0; i < 1000; ++i) {
      assert.equal(e.probe(i), i + 6 * String(i).length)
      assert.equal(e.probe(-1), 1)
      assert.equal(e.live(), 0n)
    }
    assert.equal(e.memory.buffer.byteLength, size)
  })
}
