import { execFileSync, spawn, spawnSync } from 'node:child_process'
import { once } from 'node:events'
import { createInterface } from 'node:readline'
import assert from 'node:assert/strict'
import { mkdtempSync, readFileSync, writeFileSync, rmSync, readdirSync, renameSync, truncateSync } from 'node:fs'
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
    // The referenced member of the second archive starts beyond a whole
    // input chunk. Linking must not stop at the header or a chunk boundary.
    if (n === 8) {
      writeFileSync(join(cwd, 'pad.c'), 'const unsigned char padding[1049613] = { 1 };\n')
      execFileSync(cc, ['-c', 'pad.c', '-o', 'pad.o'], { cwd })
    }
    const members = n === 8 ? ['pad.o', 'math.o'] : ['math.o']
    execFileSync(ar, ['rcs', archive, ...members], { cwd })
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
  // A sparse file one byte over the limit must fail before staging its contents.
  writeFileSync(join(cwd, archive), '!<arch>\n')
  truncateSync(join(cwd, archive), 256 * 1024 * 1024 + 1)
  const oversized = compile('--link-archive', archive)
  assert.equal(oversized.status, 1)
  assert.match(oversized.stderr, /byte limit/)
  assert.deepEqual(readFileSync(join(cwd, exe)), before)
  writeFileSync(join(cwd, 'main.te'), source.replace('teyra_test_add', 'bad-symbol'))
  assert.match(compile().stderr, /identifier/)
  assert.match(compile('--link-archive', '-Wl,foo').stderr, /archive path/)
  assert.ok(!readdirSync(join(cwd, '.teyra/build')).some(n => n.startsWith('.archives-')))
})

test('run --dev --watch relinks only after a valid archive replacement', async t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra archive watch '))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const suffix = process.platform === 'win32' ? '.lib' : '.a'
  const file = name => join(cwd, name + suffix)
  const archive = file('math library')
  writeFileSync(join(cwd, 'project.json'), JSON.stringify({ name: 'archive-watch', type: 'server', entry: 'main.te' }))
  writeFileSync(join(cwd, 'main.te'),
    'import native fn answer(x: i32): i32 from "static" as "teyra_test_add";\n' +
    'fn main(): int => int(unsafe answer(35));\n')
  for (const n of [7, 8]) {
    writeFileSync(join(cwd, 'math.c'), 'int teyra_test_add(int x) { return x + ' + n + '; }\n')
    execFileSync(cc, ['-c', 'math.c', '-o', 'math.o'], { cwd })
    execFileSync(ar, ['rcs', file(n), 'math.o'], { cwd })
  }
  renameSync(file(7), archive)
  writeFileSync(file('broken'), '!<arch>\n')
  const child = spawn(compiler, ['run', '--dev', '--watch', '--target', 'host',
    '--session-child', cwd, '--link-archive', archive], {
    cwd, env: { ...process.env, TEYRA_BUILD_WORKER: '0', NO_COLOR: '1', TEYRA_BUILD_PROGRESS: 'plain' }
  })

  let phase = 0
  let log = ''
  const finished = once(child, 'close')
  const deadline = setTimeout(() => child.kill(), 300000)
  try {
    for await (const line of createInterface({ input: child.stderr })) {
      log = (log + line + '\n').slice(-3000)
      if ((phase === 0 || phase === 2) && line.includes('build failed')) {
        child.stdin.end('q')
      } else if (phase === 0 && line.includes('process exited with status 42')) {
        renameSync(file('broken'), archive)
        phase = 1
      } else if (phase === 1 && line.includes('regular ar or COFF')) {
        renameSync(file(8), archive)
        phase = 2
      } else if (phase === 2 && line.includes('process exited with status 43')) {
        phase = 3
        child.stdin.end('q')
      }
    }
    const [code] = await finished
    assert.equal(code, 0, log)
    assert.equal(phase, 3, log)
  } finally {
    clearTimeout(deadline)
    if (child.exitCode === null && child.signalCode === null) child.kill()
    await finished
  }
})
