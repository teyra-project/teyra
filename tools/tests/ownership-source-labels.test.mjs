import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

test('ownership distinguishes sibling imports with matching private type names', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-ownership-labels-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const compiler = process.env.TEYRA || 'teyra'
  for (const name of ['app', 'lib-a', 'lib-b']) {
    mkdirSync(join(cwd, name))
    writeFileSync(join(cwd, name, 'storage.te'), [
      'struct Work { value: int; }',
      'export fn read(): int { const w = new Work { value: 1 }; return w.value; }'
    ].join('\n'))
  }
  const imports = [
    'import { read as a } from "../lib-a/storage";',
    'import { read as b } from "../lib-b/storage";',
    'import { read as local } from "./storage";'
  ]
  function graph(rows) {
    writeFileSync(join(cwd, 'app/main.te'), [...rows, 'fn main() { const n = a() + b() + local(); }'].join('\n'))
    const result = execFileSync(compiler, ['graph', 'main.te', '--format', 'json'], {
      cwd: join(cwd, 'app'), encoding: 'utf8', env: { ...process.env, TEYRA_BUILD_WORKER: '0' }
    })
    assert.ok(!result.includes(cwd) && !result.includes('lib-a') && !result.includes('lib-b'))
    const nodes = JSON.parse(result).nodes.filter(n => n.name === 'Work')
    assert.equal(nodes.length, 3)
    assert.equal(new Set(nodes.map(n => n.module)).size, 3)
    assert.ok(nodes.some(n => n.id === 'storage::Work'))
    return nodes.map(n => n.id)
  }
  assert.deepEqual(graph(imports), graph(imports.reverse()))
})
