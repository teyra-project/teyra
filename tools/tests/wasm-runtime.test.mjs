import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, copyFileSync, rmSync, realpathSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
const cli = env.TEYRA || 'teyra'
const wasmTools = env.WASM_TOOLS || 'wasm-tools'
const source = name => fileURLToPath(new URL('../../compiler/tests/fixtures/wasm/' + name + '.te', import.meta.url))
const wat = name => fileURLToPath(new URL('../../runtime/wasm-host/tests/' + name + '.wat', import.meta.url))

function run(command, args, cwd) {
  const result = spawnSync(command, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
  assert.equal(result.status, 0, result.error?.message ?? result.stderr + result.stdout)
}

test('Teyra embeds core and component instances and shares only explicitly granted imports',
     { skip: !env.TEYRA_WASM_PROVIDER && 'build runtime/wasm-host and set TEYRA_WASM_PROVIDER' }, t => {
  const cwd = realpathSync(mkdtempSync(join(tmpdir(), 'teyra wasm ')))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const provider = realpathSync(env.TEYRA_WASM_PROVIDER)
  copyFileSync(source('multi_memory'), join(cwd, 'core.te'))
  run(cli, ['build', 'core.te', '--lib', '--target', 'wasm32-unknown-unknown',
            '--wasm-backend', 'direct', '-o', 'core.wasm'], cwd)
  execFileSync(wasmTools, ['parse', wat('echo'), '-o', 'echo.wasm'], { cwd })
  copyFileSync(source('embedded_host'), join(cwd, 'app.te'))
  run(cli, ['run', 'app.te', '--memory-check', '--', provider, 'core.wasm', 'echo.wasm'], cwd)
  for (const part of ['provider', 'consumer']) {
    execFileSync(wasmTools, ['parse', wat(part), '-o', part + '.wasm'], { cwd })
  }
  copyFileSync(source('embedded_link'), join(cwd, 'link.te'))
  run(cli, ['run', 'link.te', '--memory-check', '--', provider, 'consumer.wasm', 'provider.wasm'], cwd)
  execFileSync(wasmTools, ['parse', wat('async'), '-o', 'async.wasm'], { cwd })
  execFileSync(wasmTools, ['parse', wat('async-client'), '-o', 'async-client.wasm'], { cwd })
  // Provide a second, unambiguous export name while using the same suspending guest.
  writeFileSync(join(cwd, 'later.wat'), readFileSync(wat('async'), 'utf8').replace('"twice"', '"later"'))
  execFileSync(wasmTools, ['parse', 'later.wat', '-o', 'later.wasm'], { cwd })
  execFileSync(wasmTools, ['parse', wat('mixed-client'), '-o', 'mixed.wasm'], { cwd })
  copyFileSync(source('embedded_async'), join(cwd, 'async.te'))
  run(cli, ['run', 'async.te', '--memory-check', '--', provider, 'async.wasm', 'async-client.wasm',
            'provider.wasm', 'later.wasm', 'mixed.wasm'], cwd)
  if (process.platform === 'win32') return // std/interop/mods additionally requires POSIX source/process adapters.
  execFileSync(wasmTools, ['parse', wat('counter'), '-o', 'counter.wasm'], { cwd })
  copyFileSync(source('embedded_mods'), join(cwd, 'mods.te'))
  run(cli, ['run', 'mods.te', '--memory-check', '--', provider, 'counter.wasm', process.execPath, cwd], cwd)
})
