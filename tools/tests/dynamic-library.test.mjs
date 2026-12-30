import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, writeFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

function exercise(t, fixture, expected) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra library '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  const source = new URL(fixture, import.meta.url)
  copyFileSync(fileURLToPath(source), join(cwd, 'main.te'))
  const library = join(cwd, 'тест 🌍.' + ({ darwin: 'dylib', win32: 'dll' }[process.platform] ?? 'so'))
  writeFileSync(join(cwd, 'math.c'), `#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API
#endif

API int teyra_test_add(int a, int b) { return a + b; }
API int teyra_test_visit(int (*next)(int)) { return next(40) + 1; }
`)
  const shared = { darwin: ['-dynamiclib'], win32: ['-shared'] }[process.platform] ?? ['-shared', '-fPIC']
  execFileSync(process.env.CC || 'clang', [...shared, 'math.c', '-o', library], { cwd })
  const compiler = process.env.TEYRA || 'teyra'
  const run = spawnSync(compiler, ['run', 'main.te', '--memory-check', '--', library],
                        { cwd, env, encoding: 'utf8', timeout: 90000 })
  assert.equal(run.status, expected, run.error?.message ?? run.stderr)
}

test('native symbol leases outlive close, reject stale aliases and release the library', t => {
  exercise(t, '../../compiler/tests/fixtures/ffi/dynamic_library.te', 42)
})

test('reentrant close waits for all independent symbols while cloned leases expire together', t => {
  exercise(t, './fixtures/native-reentrant-close.te', 43)
})
