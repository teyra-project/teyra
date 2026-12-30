import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, writeFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

test('native symbol leases outlive close, reject stale aliases and release the library', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra library '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  const source = new URL('../../compiler/tests/fixtures/ffi/dynamic_library.te', import.meta.url)
  copyFileSync(fileURLToPath(source), join(cwd, 'main.te'))
  const library = join(cwd, 'test.' + ({ darwin: 'dylib', win32: 'dll' }[process.platform] ?? 'so'))
  writeFileSync(join(cwd, 'math.c'), '#ifdef _WIN32\n__declspec(dllexport)\n#endif\n' +
              'int teyra_test_add(int a, int b) { return a + b; }\n')
  const shared = process.platform === 'darwin' ? ['-dynamiclib'] : ['-shared', '-fPIC']
  execFileSync(process.env.CC || 'clang', [...shared, 'math.c', '-o', library], { cwd })
  const compiler = process.env.TEYRA || 'teyra'
  const run = spawnSync(compiler, ['run', 'main.te', '--memory-check', '--', library],
                        { cwd, env, encoding: 'utf8', timeout: 90000 })
  assert.equal(run.status, 42, run.error?.message ?? run.stderr)
})
