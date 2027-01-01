// The full catalog tests the real target matrix, including built-in imports.
// Keep mutations inside a disposable SDK. Never change the developer's files.
import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import {
  copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync,
  renameSync, rmSync, symlinkSync, unlinkSync, writeFileSync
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
  for (const key of ['TEYRA_STD_SOURCE_DIR', 'TEYRA_STD_MANIFEST', 'TEYRA_STD_BUNDLE', 'TEYRA_CACHE']) delete env[key]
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

  function check(pattern, expectSuccess = false) {
    const run = spawnSync(compiler, ['check', 'main.te', '--cache', '--cache-report'], { cwd, env, encoding: 'utf8' })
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
  const edited = Buffer.from(text)
  edited[0] ^= 1
  writeFileSync(file, edited)
  check(/digest does not match the manifest.*std\/ui/)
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
  }
  const conflict = join(sdk, 'ui.te')
  copyFileSync(file, conflict)
  check(/source is ambiguous.*std\/ui/)
  unlinkSync(conflict)
  const mismatch = structuredClone(parsed)
  mismatch.modules.find(item => item.path === 'std/ui').source = 'text/index.te'
  writeFileSync(path, JSON.stringify(mismatch))
  check(/source name does not match|invalid or duplicated/)
  writeFileSync(path, original)
  check(/cache: (hit|miss)/, true)
})
