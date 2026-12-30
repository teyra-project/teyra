import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const cc = process.env.CC || 'clang'
const windows = process.platform === 'win32'
const darwin = process.platform === 'darwin'
const ar = process.env.AR || (windows ? 'llvm-ar' : 'ar')
const ext = windows ? '.dll' : darwin ? '.dylib' : '.so'
const guide = readFileSync(new URL('../../FFI.md', import.meta.url), 'utf8').replaceAll('\r\n', '\n')

test('FFI guide links a local archive, loads an optional library and exports a C header', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra ffi guide '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  function run(command, ...args) {
    const result = spawnSync(command, args, { cwd, env, encoding: 'utf8', timeout: 90000 })
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    return result.stdout.trim()
  }

  // Each example follows its first filename mention. Compile the guide's
  // actual source so a signature or lifetime change cannot silently drift.
  for (const name of ['counter.c', 'main.te', 'optional.te', 'provider.te', 'consumer.c']) {
    const at = guide.indexOf('`' + name + '`')
    assert.ok(at >= 0, name)
    const block = /^```(te|c)\n([\s\S]*?)^```/m.exec(guide.slice(at))
    assert.ok(block && name.endsWith('.' + block[1]), name)
    writeFileSync(join(cwd, name), block[2])
  }

  const archive = windows ? 'counter.lib' : 'libcounter.a'
  const object = windows ? 'counter.obj' : 'counter.o'
  run(cc, '-c', 'counter.c', '-o', object)
  run(ar, 'rcs', archive, object)
  assert.equal(run(compiler, 'run', 'main.te', '--prod', '--link-archive', archive), '42')

  const shared = (windows ? 'counter' : 'libcounter') + ext
  const flags = darwin ? ['-dynamiclib'] : windows ? ['-shared'] : ['-shared', '-fPIC']
  run(cc, ...flags, 'counter.c', '-o', shared)
  assert.equal(run(compiler, 'run', 'optional.te', '--memory-check', '--', join(cwd, shared)), '42')

  run(compiler, 'build', 'provider.te', '--lib', '--prod', '-o', 'provider' + ext)
  assert.match(readFileSync(join(cwd, 'provider.h'), 'utf8'), /int32_t counter_add\(int32_t \w+, int32_t \w+\)/)
  if (!windows) {
    const rpath = darwin ? '@loader_path' : '$ORIGIN'
    run(cc, 'consumer.c', './provider' + ext, '-Wl,-rpath,' + rpath, '-o', 'consumer')
    assert.equal(run(join(cwd, 'consumer')), '42')
  }
})
