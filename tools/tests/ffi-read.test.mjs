import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { appendFileSync, cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, join } from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

const repo = fileURLToPath(new URL('../../', import.meta.url))

test('packed foreign UTF-8 reads require all original library implementations', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-ffi-read-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const root = join(cwd, 'std')
  cpSync(join(repo, 'std'), root, { recursive: true, filter: p => !['.teyra', 'dist'].includes(basename(p)) })
  const compiler = process.env.TEYRA || 'teyra'
  const env = { ...process.env, TEYRA_BUILD_WORKER: 'off', TEYRA_STD_SOURCE_DIR: root }
  delete env.TEYRA_STD_MANIFEST
  delete env.TEYRA_STD_BUNDLE
  writeFileSync(join(cwd, 'main.te'), [
    'import { readUtf8, nullPointer } from "std/ffi";',
    'fn main() { const a = unsafe readUtf8(nullPointer(), 32); }'
  ].join('\n'))

  function fast() {
    execFileSync(compiler, ['emit-ir', 'main.te', '-o', 'out.ll'], { cwd, env })
    return readFileSync(join(cwd, 'out.ll'), 'utf8').includes('call void @vr_ffi_read_utf8(')
  }
  assert.ok(fast())
  for (const name of ['ffi', 'raw', 'text']) {
    const path = join(root, name, 'index.te')
    const original = readFileSync(path)
    appendFileSync(path, '\n// Valid SDK overlay with distinct body.\n')
    assert.equal(fast(), false, name)
    writeFileSync(path, original)
  }
  assert.ok(fast())
})
