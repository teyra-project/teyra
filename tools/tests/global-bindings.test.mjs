import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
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
