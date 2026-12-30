import { execFileSync, spawnSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { mkdtempSync, readFileSync, writeFileSync, rmSync, readdirSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const cc = process.env.CC || 'clang'
const ar = process.env.AR || (process.platform === 'win32' ? 'llvm-ar' : 'ar')
const exe = process.platform === 'win32' ? 'app.exe' : 'app'

test('static FFI resolves real archive members and cannot reuse an old archive receipt', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra static '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  const compile = (...flags) => spawnSync(compiler, ['build', 'main.te', '--prod', ...flags, '-o', exe],
                                          { cwd, env, encoding: 'utf8', timeout: 90000 })
  const archive = process.platform === 'win32' ? 'math library.lib' : 'math library.a'
  const source = 'import native fn answer(x: i32): i32 from "static" as "teyra_test_add";\n' +
                 'fn main(): int => int(unsafe answer(35));\n'
  writeFileSync(join(cwd, 'main.te'), source)
  const missing = compile()
  assert.equal(missing.status, 1)
  assert.match(missing.stderr, /--link-archive/)
  for (const n of [7, 8]) {
    writeFileSync(join(cwd, 'math.c'), 'int teyra_test_add(int x) { return x + ' + n + '; }\n')
    execFileSync(cc, ['-c', 'math.c', '-o', 'math.o'], { cwd })
    execFileSync(ar, ['rcs', archive, 'math.o'], { cwd })
    const result = compile('--link-archive', archive)
    assert.equal(result.status, 0, result.error?.message ?? result.stderr)
    for (const f of ['math.c', 'math.o', archive]) rmSync(join(cwd, f))
    assert.equal(spawnSync(join(cwd, exe), [], { cwd, env }).status, 35 + n)
  }
  const before = readFileSync(join(cwd, exe))
  for (const invalid of ['!<thin>\n' + 'x'.repeat(80), '!<arch>\n', 'arbitrary']) {
    writeFileSync(join(cwd, archive), invalid)
    const error = compile('--link-archive', archive)
    assert.equal(error.status, 1)
    assert.match(error.stderr, /regular ar or COFF/)
    assert.deepEqual(readFileSync(join(cwd, exe)), before)
  }
  writeFileSync(join(cwd, 'main.te'), source.replace('teyra_test_add', 'bad-symbol'))
  assert.match(compile().stderr, /identifier/)
  assert.match(compile('--link-archive', '-Wl,foo').stderr, /archive path/)
  assert.ok(!readdirSync(join(cwd, '.teyra/build')).some(n => n.startsWith('.archives-')))
})
