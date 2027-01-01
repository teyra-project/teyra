import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, join } from 'node:path'
import test from 'node:test'

function program(t, files) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-global-bindings-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  for (const [name, source] of Object.entries(files)) writeFileSync(join(cwd, name), source)
  const env = { ...process.env, TEYRA_BUILD_WORKER: 'off' }
  const cli = (...args) => execFileSync(process.env.TEYRA || 'teyra', args, {
    cwd, env, encoding: 'utf8', timeout: 90000
  })
  cli('emit-ir', 'main.te', '-o', 'test.ll')
  cli('run', 'main.te', '--memory-check')
  return readFileSync(join(cwd, 'test.ll'), 'utf8')
}

test('immutable literals avoid runtime cells across native modules, including owned text', t => {
  const literal = name => readFileSync(new URL(
    '../../compiler/tests/fixtures/wasi/' + name + '.te', import.meta.url), 'utf8')
  const ir = program(t, {
    'literal_globals_values.te': literal('literal_globals_values'),
    'main.te': literal('literal_globals')
  })
  assert.doesNotMatch(ir, /call (?:ptr|i64|i32) @vr_context_(?:type_key|init_default|lookup)\(/)
})

test('computed and mutable globals still initialize once and observe writes in order', t => {
  const ir = program(t, { 'main.te': `
let calls: int = 0;
fn next(): int { calls += 1; return calls; }
const first = next();
let changed: int = next();
fn main(): int {
    if calls != 0 || first != 1 || first != 1 { return 1; }
    changed = 12;
    if calls != 2 || changed != 12 { return 2; }
    changed += 3;
    if changed != 15 || first != 1 || calls != 2 { return 3; }
    return 0;
}` })
  assert.match(ir, /call i32 @vr_context_init_default\(/)
})

test('scalar cells keep separate identities and preserve the SDK borrow guard', t => {
  const ir = program(t, { 'main.te': `
import { cell, load, save } from "std/globals";
import { write, read } from "std/memory";
struct Key {}
fn initial(): int => 42;
let first: int = 1;
let second: int = 1;
let ratio: f32 = f32(0.5);
let flag: bool = false;
let byte: u8 = u8(1);
fn main(): int {
    first += 4;
    second -= 4;
    ratio *= f32(2.0);
    flag = !flag;
    byte = u8(254);
    if first != 5 || second != -3 || ratio != f32(1.0) || !flag || byte != u8(254) { return 1; }
    if load<Key, int>(initial) != 42 { return 2; }
    const shared = cell<Key, int>(initial);
    write(shared, value => { value = 43; });
    if load<Key, int>(initial) != 43 { return 3; }
    save<Key, int>(initial, 60);
    if read(shared, value => value + 1) != 61 || first != 5 { return 4; }
    return 0;
}` })
  assert.match(ir, /call ptr @vr_global_lookup\(ptr @/)
  assert.match(ir, /call void @vr_global_remember\(ptr @/)
  assert.match(ir, /call ptr @vr_shared_borrow\(ptr %storage, i32 1\)/)
})

test('the scalar fast path requires the exact globals and context implementations', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-global-sources-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const root = join(cwd, 'std')
  cpSync(new URL('../../std/', import.meta.url), root, {
    recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p))
  })
  const env = { ...process.env, TEYRA_BUILD_WORKER: 'off', TEYRA_STD_SOURCE_DIR: root }
  delete env.TEYRA_STD_MANIFEST
  delete env.TEYRA_STD_BUNDLE
  writeFileSync(join(cwd, 'main.te'), 'let counter: int = 0; fn main(): int { counter += 1; return counter; }')
  function cached() {
    execFileSync(process.env.TEYRA || 'teyra', ['emit-ir', 'main.te', '-o', 'out.ll'], { cwd, env })
    return readFileSync(join(cwd, 'out.ll'), 'utf8').includes('call ptr @vr_global_lookup(')
  }
  assert.equal(cached(), true)
  for (const name of ['globals', 'context']) {
    const path = join(root, name, 'index.te')
    const source = readFileSync(path, 'utf8')
    writeFileSync(path, source + '\n// Alternate implementation.\n')
    assert.equal(cached(), false, name)
    writeFileSync(path, source)
  }
  assert.equal(cached(), true)
})

for (const mode of ['--dev', '--prod']) {
  test(`warmed scalar cells reject reentrant reads and writes in ${mode}`, t => {
    const cwd = mkdtempSync(join(tmpdir(), 'teyra-global-loan-'))
    t.after(() => rmSync(cwd, { recursive: true, force: true }))
    const env = { ...process.env, TEYRA_BUILD_WORKER: 'off' }
    for (const [name, operation] of [
      ['read', 'fn nested(): int => count;'],
      ['write', 'fn nested(): int { count = 4; return 0; }']
    ]) {
      writeFileSync(join(cwd, 'main.te'), `
let count: int = 1;
${operation}
fn main(): int {
    if count != 1 { return 2; }
    const loan: &mut int = &mut count;
    const result = nested();
    loan += 1;
    return result;
}`)
      const exe = join(cwd, name + (process.platform === 'win32' ? '.exe' : ''))
      const built = spawnSync(process.env.TEYRA || 'teyra', ['build', 'main.te', mode, '-o', exe],
        { cwd, env, encoding: 'utf8', timeout: 90000 })
      assert.equal(built.status, 0, built.stderr)
      assert.doesNotMatch(built.stderr, /ignoring invalid debug info/)
      const run = spawnSync(exe, [], { cwd, env, encoding: 'utf8', timeout: 15000 })
      assert.equal(run.status, 70, run.stderr)
      assert.match(run.stderr, /conflicting shared payload access/)
    }
  })
}
