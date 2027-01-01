import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import { mkdtempSync, readdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const env = { ...process.env, TEYRA_BUILD_WORKER: 'off' }
for (const name of ['TEYRA_STD_BUNDLE', 'TEYRA_STD_SOURCE_DIR', 'TEYRA_STD_MANIFEST', 'TEYRA_CACHE',
  'TEYRA_NATIVE_SDK_SOURCE_DIR', 'TEYRA_NATIVE_SDK_MANIFEST']) delete env[name]

function fixture(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-cache-leaf-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const write = (path, source) => writeFileSync(join(cwd, path), source)
  const index = () => {
    const dir = join(cwd, '.teyra/cache/parsed-v1')
    const files = readdirSync(dir).filter(f => f.endsWith('.graph'))
    assert.equal(files.length, 1)
    const path = join(dir, files[0])
    const [header, digest, json] = readFileSync(path, 'utf8').split('\n')
    assert.equal(createHash('sha256').update(json).digest('hex'), digest)
    return { path, header, doc: JSON.parse(json) }
  }
  function invoke(expectError = false, useCache = true) {
    const args = ['check', 'main.te']
    if (useCache) args.push('--cache', '--cache-report')
    const result = spawnSync(cli, args, { cwd, encoding: 'utf8', env })
    assert.ifError(result.error)
    assert.equal(result.status, expectError ? 1 : 0, result.stderr + result.stdout)
    return result.stderr
  }
  const reject = () => {
    const first = invoke(true)
    assert.equal(first, invoke(true, false))
    assert.equal(first, invoke(true))
    assert.doesNotMatch(first, /cache: hit/)
  }
  const edit = (misses = 1) => {
    const report = invoke()
    assert.match(report, /miss stored/)
    assert.match(report, new RegExp('parsed [1-9][0-9]* hit ' + misses + ' miss stored: checked independent modules'))
    assert.match(invoke(), /cache: hit/)
    return index().doc.receipt
  }
  write('main.te', 'import { scale } from "./scale"; import { offset } from "./offset"; fn main(): int => offset(scale(3));')
  write('scale.te', 'fn local(x: int): int => x + 1;\nexport fn scale(x: int): int => local(x) * 2;')
  write('offset.te', 'export fn offset(x: int): int { return x - 5; }')
  assert.match(invoke(), /miss stored/)
  assert.match(invoke(), /cache: hit/)
  return { cwd, invoke, write, edit, index, reject }
}

test('rechecking isolated modules gives exactly the whole-project identity', t => {
  const { cwd, invoke, write, edit, index } = fixture(t)
  const before = index().doc.receipt
  write('offset.te', 'export fn offset(x: int): int { return x - 6; }')
  const first = edit()
  assert.notEqual(first, before)
  write('offset.te', 'export fn offset(x: int): int { const n = x - 16; return n * n; }')
  write('scale.te', 'fn local(x: int): int => x + 8;\nexport fn scale(x: int): int => local(x) * 2;')
  const second = edit(2)
  assert.notEqual(second, first)
  rmSync(join(cwd, '.teyra/cache'), { recursive: true })
  assert.match(invoke(), /miss stored.*parsed 0 hit/)
  assert.equal(index().doc.receipt, second)
})

test('body errors do not publish success, including in unreachable declarations', t => {
  const { write, reject, edit } = fixture(t)
  write('offset.te', 'export fn offset(x: int): int { return "wrong"; }')
  reject()
  write('offset.te', 'export fn offset(x: int): int { return x * 2; }')
  edit()
  write('scale.te', 'fn local(x: int): int => missing;\nexport fn scale(x: int): int => x;')
  reject()
  write('scale.te', 'fn local(x: int): int => x + 1;\nexport fn scale(x: int): int => x;')
  edit()
  write('scale.te', 'fn local(x: int): int => x;\nexport fn scale(x: int): int => ;')
  reject()
})

test('signature, visibility, imports and target candidates invalidate caller proofs', t => {
  const { write, invoke, reject } = fixture(t)
  write('offset.te', 'export fn offset(x: int): string => "ok";')
  reject()
  write('offset.te', 'fn offset(x: int): int => x;')
  reject()
  write('offset.te', 'import { two } from "./extra"; export fn offset(x: int): int => x + two();')
  reject()
  write('extra.te', 'export fn two(): int => 2;')
  assert.match(invoke(), /parsed 0 hit/)
  assert.match(invoke(), /cache: hit/)
  const os = { darwin: 'macos', win32: 'windows', linux: 'linux' }[process.platform]
  if (os) {
    write('scale.te', 'fn local(x: int): int => x;\nexport fn scale(x: int): int => x;')
    write('scale.' + os + '.te', 'export fn scale(x: int): int => "wrong";')
    reject()
  }
})

test('a modified interface digest cannot authorize a stale receipt', t => {
  const { index, write, reject } = fixture(t)
  const { path, header, doc } = index()
  const scale = doc.modules.find(row => row.path === 'scale.te')
  const offset = doc.modules.find(row => row.path === 'offset.te')
  assert.equal(scale.leaf.length, 64)
  offset.leaf = scale.leaf
  const updated = JSON.stringify(doc)
  const digest = createHash('sha256').update(updated).digest('hex')
  writeFileSync(path, [header, digest, updated].join('\n'))
  write('offset.te', 'fn local(x: int): int => x + 1;\nexport fn scale(x: int): int => local(x) * 2;')
  reject()
})

test('a renamed file row with a fresh checksum cannot redirect a checked module', t => {
  const { index, write, reject } = fixture(t)
  const { path, header, doc } = index()
  doc.modules.find(row => row.path === 'offset.te').path = 'other.te'
  const updated = JSON.stringify(doc)
  const digest = createHash('sha256').update(updated).digest('hex')
  writeFileSync(path, [header, digest, updated].join('\n'))
  write('other.te', 'export fn offset(x: int): int { return x - 5; }')
  write('offset.te', 'export fn offset(x: int): int { return "broken"; }')
  reject()
})

test('a new symlink cannot reuse the old canonical module identity', t => {
  const { cwd, write, invoke } = fixture(t)
  write('alias.te', 'export fn offset(x: int): int { return x - 5; }')
  rmSync(join(cwd, 'offset.te'))
  try {
    symlinkSync('alias.te', join(cwd, 'offset.te'), 'file')
  } catch (error) {
    if (error.code === 'EPERM') return t.skip('creating symlinks is unavailable')
    throw error
  }
  assert.match(invoke(), /parsed 0 hit/)
})
