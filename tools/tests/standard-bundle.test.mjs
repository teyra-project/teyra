// The full catalog tests the real target matrix, including built-in imports.
// Keep mutations inside a disposable SDK. Never change the developer's files.
import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import {
  copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync,
  renameSync, rmSync, statSync, symlinkSync, truncateSync, unlinkSync, utimesSync, writeFileSync
} from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const repo = fileURLToPath(new URL('../../', import.meta.url))
const compiler = process.env.TEYRA || 'teyra'

test('bundle validation binds all source bodies, paths and target rows, even on a cache hit', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-bundle-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const sdk = join(cwd, 'std')
  const path = join(sdk, '.teyra-standard-bundle.json')
  const env = { ...process.env, TEYRA_BUILD_WORKER: 'off' }
  for (const key of ['TEYRA_STD_SOURCE_DIR', 'TEYRA_STD_MANIFEST', 'TEYRA_STD_BUNDLE',
    'TEYRA_STD_BUNDLE_WORKERS', 'TEYRA_CACHE']) delete env[key]
  cpSync(join(repo, 'std'), sdk, { recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p)) })
  if (!existsSync(path)) {
    mkdirSync(join(cwd, 'tools'))
    copyFileSync(join(repo, 'tools/standard_exports.json'), join(cwd, 'tools/standard_exports.json'))
    execFileSync(compiler, ['run', 'tools/generate_std_bundle.te', '--', '--project', cwd], { cwd: repo, env })
  }
  env.TEYRA_STD_BUNDLE = sdk
  writeFileSync(join(cwd, 'main.te'), 'import { indexOf } from "std/text"; fn main(){const p=indexOf("abc","b",0);}')
  const original = readFileSync(path, 'utf8')
  const parsed = JSON.parse(original)
  const lines = parsed.importIndex.split('\n')
  const specific = lines.find(s => /^[^\t]+\t[^\t*]+\t[^\t*]+\t/.test(s))
  const wildcard = lines.find(s => s.includes('\t*\t*\t'))
  assert.ok(specific && wildcard)
  const [name, os, arch] = specific.split('\t')

  function check(pattern, expectSuccess = false, overrides = {}) {
    const run = spawnSync(compiler, ['check', 'main.te', '--cache', '--cache-report'],
      { cwd, env: { ...env, ...overrides }, encoding: 'utf8' })
    assert.ifError(run.error)
    const output = run.stdout + run.stderr
    assert.equal(run.status, expectSuccess ? 0 : 1, output)
    assert.match(output, pattern)
  }
  function invalid(rows, pattern) {
    const importIndex = rows.join('\n')
    const importIndexDigest = createHash('sha256').update(importIndex).digest('hex')
    writeFileSync(path, JSON.stringify({ ...parsed, importIndex, importIndexDigest }))
    check(pattern)
  }

  check(/cache: miss/, true)
  check(/cache: hit/, true)
  const serial = { TEYRA_STD_BUNDLE_WORKERS: '0' }
  const portable = { TEYRA_DISABLE_NATIVE_SHA256: '1' }
  check(/cache: hit/, true, serial)
  check(/cache: (hit|miss)/, true, portable)
  // Hold some or all 16 worker slots in-process. The loader must verify
  // each remaining partition synchronously, including when launch fails
  // after a few successful starts. Exercise cleanup even on a bad digest.
  const probe = join(cwd, process.platform === 'win32' ? 'audit.exe' : 'audit')
  execFileSync(compiler, ['build', join(repo, 'tools/tests/standard_bundle_workers_selftest.te'),
    '--memory-check', '-o', probe], { cwd, env: { ...env, TEYRA_CACHE: '0' } })
  function audit(mode, invalid = false) {
    const run = spawnSync(probe, mode ? [mode] : [], { cwd, env, encoding: 'utf8', timeout: 60000 })
    assert.ifError(run.error)
    const output = run.stdout + run.stderr
    assert.equal(run.status, invalid ? 1 : 0, output)
    if (invalid) assert.match(output, /digest does not match the manifest.*std\/ui/)
  }
  for (const mode of ['', 'partial', 'full']) audit(mode)
  invalid([...lines, specific], /duplicate row/)
  invalid([...lines, wildcard], /duplicate row/)
  invalid([...lines, name + '\t*\t*\t'], /mixes wildcard and target rows/)
  invalid([lines[0], name + '\t*\t*\t', ...lines.slice(1)], /mixes wildcard and target rows/)
  invalid(lines.filter(s => s !== specific), /missing target rows/)
  invalid(lines.filter(s => s !== wildcard), /missing target rows/)
  for (const [system, machine] of [['*', arch], [os, '*'], ['bogus', arch], [os, 'bogus']]) {
    invalid([...lines, [name, system, machine, ''].join('\t')], /invalid target row/)
  }
  for (const [imports, error] of [
    ['std/io,std/io', /invalid import/],
    ['std/text,std/text', /invalid import/],
    ['std/no-such-library', /missing module/],
    ['std/text,', /invalid import/]
  ]) {
    invalid(lines.map(s => s === specific ? [name, os, arch, imports].join('\t') : s), error)
  }
  invalid([...lines, ''], /invalid row/)
  writeFileSync(path, original)
  const file = join(sdk, 'ui/index.te')
  const text = readFileSync(file)
  const { atime, mtime } = statSync(file)
  const edited = Buffer.from(text)
  edited[0] ^= 1
  writeFileSync(file, edited)
  utimesSync(file, atime, mtime)
  check(/digest does not match the manifest.*std\/ui/)
  check(/digest does not match the manifest.*std\/ui/, false, serial)
  check(/digest does not match the manifest.*std\/ui/, false, portable)
  for (const mode of ['', 'partial', 'full']) audit(mode, true)
  writeFileSync(file, text)
  const other = join(cwd, 'outside.te')
  renameSync(file, other)
  check(/source is missing.*std\/ui/)
  if (process.platform !== 'win32') {
    symlinkSync(other, file)
    check(/source is not a file.*std\/ui|resolves outside its root/)
    unlinkSync(file)
  }
  renameSync(other, file)
  if (process.platform !== 'win32') {
    const folder = join(sdk, 'ui')
    const outside = join(cwd, 'outside-ui')
    renameSync(folder, outside)
    symlinkSync(outside, folder)
    check(/resolves outside its root/)
    unlinkSync(folder)
    renameSync(outside, folder)
    // The same bytes via a directory alias inside the bundle are also
    // invalid, even if the target itself is a regular file.
    const alias = join(sdk, 'ui-alias')
    renameSync(folder, alias)
    symlinkSync(alias, folder)
    check(/path alias|linked/)
    check(/path alias|linked/, false, serial)
    unlinkSync(folder)
    renameSync(alias, folder)
  }
  const conflict = join(sdk, 'ui.te')
  copyFileSync(file, conflict)
  check(/source is ambiguous.*std\/ui/)
  unlinkSync(conflict)
  const mismatch = structuredClone(parsed)
  mismatch.modules.find(item => item.path === 'std/ui').source = 'text/index.te'
  writeFileSync(path, JSON.stringify(mismatch))
  check(/source name does not match|invalid or duplicated/)
  for (const name of ['../ui/index.te', 'ui/../ui/index.te', '/ui/index.te', 'ui\\index.te']) {
    mismatch.modules.find(item => item.path === 'std/ui').source = name
    writeFileSync(path, JSON.stringify(mismatch))
    check(/invalid or duplicated/)
  }
  // Sparse extension exercises the actual limits without allocating or
  // hashing oversized inputs. Budget failures must precede digest errors.
  writeFileSync(path, original)
  truncateSync(file, 16 * 1024 * 1024 + 1)
  check(/file or aggregate byte budget/)
  check(/file or aggregate byte budget/, false, portable)
  writeFileSync(file, text)
  const large = parsed.modules.slice(-5).map(m => join(sdk, m.source))
  const bodies = large.map(p => readFileSync(p))
  for (const p of large) truncateSync(p, 16 * 1024 * 1024)
  check(/file or aggregate byte budget/)
  check(/file or aggregate byte budget/, false, serial)
  large.forEach((p, i) => writeFileSync(p, bodies[i]))
  truncateSync(path, 8 * 1024 * 1024 + 1)
  check(/manifest exceeds 8388608 bytes/)
  writeFileSync(path, original)
  check(/cache: (hit|miss)/, true)
})
