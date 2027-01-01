import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const cli = process.env.TEYRA || 'teyra'
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']
const fixtures = new URL('../../compiler/tests/fixtures/wasm/', import.meta.url)

function project(t, name, backend, main = '', { mvp = false, modules = [], reject } = {}) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-async-control-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const source = readFileSync(new URL(name + '.te', fixtures), 'utf8')
  writeFileSync(join(cwd, 'main.te'), source + '\n' + main)
  for (const file of modules) writeFileSync(join(cwd, file), readFileSync(new URL(file, fixtures)))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'no-clang')
  const args = backend === 'native' ? ['run', 'main.te', '--memory-check'] :
    ['build', 'main.te', '--target', 'wasm32-unknown-unknown', '--lib', '--prod',
      '--wasm-backend', backend, '-o', 'guest.wasm']
  if (mvp) args.push('--wasm-features', 'none')
  const result = spawnSync(cli, args, { cwd, env, encoding: 'utf8', timeout: 120000 })
  if (reject) {
    assert.equal(result.status, 1, result.error?.message ?? result.stdout + result.stderr)
    assert.match(result.stderr, reject)
    return
  }
  assert.equal(result.status, 0, result.error?.message ?? result.stdout + result.stderr)
  if (backend === 'native') return
  const file = join(cwd, 'guest.wasm')
  if (process.env.WASM_TOOLS) {
    execFileSync(process.env.WASM_TOOLS, mvp ? ['validate', '--features=mvp', file] : ['validate', file])
  }
  const mod = new WebAssembly.Module(readFileSync(file))
  assert.deepEqual(WebAssembly.Module.imports(mod), [])
  return new WebAssembly.Instance(mod).exports
}

function repeat(memory, check) {
  check()
  const initial = memory.buffer.byteLength
  for (let i = 0; i < 128; ++i) check()
  assert.equal(memory.buffer.byteLength, initial)
}

for (const backend of backends.includes('llvm') ? ['native', ...backends] : backends) {
  test(backend + ' projects mixed enum unions and compares computed keys across suspension', t => {
    if (backend === 'native') {
      project(t, 'guest_enum_projection', backend, `fn main() {
    for (let i = 0; i < 32; i += 1) {
        if probe(i % 4) != 42 { panic("enum projection"); }
    }
}`)
    } else {
      const guest = project(t, 'guest_enum_projection', backend, '', { mvp: true })
      repeat(guest.memory, () => {
        for (let i = 0; i < 4; ++i) assert.equal(guest.probe(i), 42)
      })
    }
  })

  test(backend + ' projects checked enum constants without confusing aliases and nominal tags', t => {
    if (backend === 'native') {
      project(t, 'guest_enum_values', backend, `fn main() {
    const numbers = [-2147483648, 2147483647, -2, -1, -2];
    const values = [41, 42, 41, 4, 7, 5];
    for (let i = 0; i < 5; i += 1) {
        if numeric(i) != numbers[i] { panic("enum numbers"); }
    }
    for (let i = 0; i < 6; i += 1) {
        if mixed(i) != values[i] { panic("enum union"); }
    }
    if owners() != 42 { panic("enum owners"); }
}`)
    } else {
      const guest = project(t, 'guest_enum_values', backend, '', { mvp: true })
      const numbers = [-2147483648, 2147483647, -2, -1, -2]
      const values = [41, 42, 41, 4, 7, 5]
      const initial = guest.memory.buffer.byteLength
      for (let i = 0; i < 1001; ++i) {
        assert.equal(guest.numeric(i % numbers.length), numbers[i % numbers.length])
        assert.equal(guest.mixed(i % values.length), values[i % values.length])
        assert.equal(guest.owners(), 42)
      }
      assert.equal(guest.memory.buffer.byteLength, initial)
    }
  })
}

if (backends.includes('direct')) {
  test('direct indexes all 1024 enum constants by tag and preserves signed values', t => {
    const scalar = i => (i * 73) % 257 - 128
    const names = Array.from({ length: 1024 }, (_, i) => 'Item' + i)
    const entries = names.map((name, i) => name + '=' + scalar(i))
    const items = names.map(name => 'Large.' + name)
    const guest = project(t, 'guest_enum_values', 'direct', `enum Large { ${entries.join(',')} }
fn scalar(value: &Large): int => value;
export native fn large(i: int): int {
    const items: Large[] = [${items.join(',')}];
    return scalar(items[i]);
}`, { mvp: true })
    assert.equal(guest.large(0), scalar(0))
    const initial = guest.memory.buffer.byteLength
    for (let i = 0; i < names.length; ++i) assert.equal(guest.large(i), scalar(i))
    assert.equal(guest.memory.buffer.byteLength, initial)
  })
}

for (const backend of backends.includes('llvm') ? ['native', ...backends] : backends) {
  test(backend + ' owns an earlier argument through suspension and releases it after call or cancellation', t => {
    if (backend === 'native') {
      project(t, 'guest_pending_arguments', backend, `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe(0) != 42 || probe(1) != 1 { panic("pending argument"); }
    }
}`)
    } else {
      const guest = project(t, 'guest_pending_arguments', backend, '', { mvp: true })
      repeat(guest.memory, () => {
        assert.equal(guest.probe(0), 42)
        assert.equal(guest.probe(1), 1)
      })
    }
  })

  test(backend + ' preserves aliases while returning an owned branch or propagating an error', t => {
    if (backend === 'native') {
      project(t, 'guest_aliases', backend, `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe(0) != 42 || probe(1) != 1 || probe(2) != 2 { panic("aliased snapshot"); }
    }
}`)
    } else {
      const guest = project(t, 'guest_aliases', backend, '', { mvp: true })
      repeat(guest.memory, () => {
        for (const mode of [0, 1, 2]) assert.equal(guest.probe(mode), mode === 0 ? 42 : mode)
      })
    }
  })

  test(backend + ' resolves projected assignments after RHS side effects and suspension', t => {
    if (backend === 'native') {
      project(t, 'guest_assignment', backend, `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe() != 1 { panic("assignment order"); }
    }
}`)
    } else {
      const guest = project(t, 'guest_assignment', backend, '', { mvp: true })
      repeat(guest.memory, () => assert.equal(guest.probe(), 1))
    }
  })

  test(backend + ' matches whole results and types integer tokens in floating arrays', t => {
    if (backend === 'native') {
      project(t, 'guest_whole', backend, `fn main() {
    if probe() != 9 || matrix() != 1.0 || signedZero() != 0 { panic("checked literals or result"); }
}`)
    } else {
      const guest = project(t, 'guest_whole', backend, '', { mvp: true })
      repeat(guest.memory, () => {
        assert.equal(guest.probe(), 9)
        assert.equal(guest.matrix(), 1)
        assert.equal(guest.signedZero(), -0)
      })
    }
  })

  test(backend + ' rejects a write to the owner of a live alias', t => {
    const bad = `export native fn illegal(): int {
    let value = new Page { title: "title", rows: ["before"] };
    const alias = &value;
    value.rows[0] = "after";
    return snapshot(alias).rows[0].length;
}`
    project(t, 'guest_aliases', backend, bad + (backend === 'native' ? '\nfn main() { const _ = illegal(); }' : ''),
      { reject: /cannot change or move an owner while a reference remains in use/ })
  })
}

if (backends.includes('llvm')) {
  test('native entity metadata keeps module visibility and exact type identity', t => {
    project(t, 'guest_entity', 'native', `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe() != 1 { panic("entity schema"); }
    }
}`, { modules: ['guest_entity_owner.te'] })
  })

  test('native typed JSON releases nested payloads across errors and cancellation', t => {
    project(t, 'guest_typed_json', 'native', `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if codec() != 1 { panic("typed codec"); }
        if errors() != 1 { panic("typed errors"); }
        if projection() != 1 { panic("typed projection"); }
        for (let mode = 0; mode < 3; mode += 1) {
            if suspended(mode) != mode { panic("typed async"); }
        }
    }
}`)
  })

  test('native generic plugin methods release captured interfaces and replies', t => {
    project(t, 'guest_plugins', 'native', `fn main() {
    for (let i = 0; i < 30; i += 1) {
        if probe(0) != 42 || probe(1) != 1 || probe(2) != 2 || probe(3) != 3 { panic("plugin"); }
    }
}`)
  })

  test('native joins and borrowed array loops unwind on errors and cancellation', t => {
    project(t, 'guest_join_iteration', 'native', `fn main() {
    for (let i = 0; i < 30; i += 1) {
        for (let mode = 0; mode < 3; mode += 1) {
            const expected = mode == 0 ? 42 : mode;
            if joined(mode) != expected || walked(mode) != expected { panic("join or iteration"); }
        }
    }
}`)
  })

  test('native context dispatch drains nested work and releases cancelled or rejected inputs', t => {
    project(t, 'guest_dispatch', 'native', `fn main() {
    if !open() { panic("open"); }
    for (let i = 0; i < 30; i += 1) {
        for (let mode = 0; mode <= 2; mode += 1) {
            if sequence(mode) != 1 { panic("sequence"); }
            if suspended(mode) != 1 { panic("suspend"); }
        }
        if synchronous() != 1 { panic("sync"); }
    }
    if feedback(9999) != 0 || feedback(10000) != 1 || feedback(2) != 0 { panic("feedback"); }
    if !close() { panic("close"); }
}`)
  })

  test('native async control paths release all allocations', t => {
    project(t, 'guest_async_control', 'native', `fn main() {
    for (let mode = 0; mode < 3; mode += 1) {
        if exercise(mode) != 1 { panic("nested async control failed"); }
    }
}`)
    project(t, 'guest_nested_captures', 'native', `fn main() {
    if siblings(0) != 1 || siblings(1) != 1 { panic("borrowed siblings outlived their owner"); }
}`)
    project(t, 'guest_channel_control', 'native', `fn main() {
    if choices() != 1 || rejected() != 1 || zero() != 1 { panic("channel observer failed"); }
}`)
  })
}

for (const backend of backends) {
  test(backend + ' preserves module visibility and exact entity specializations on MVP', t => {
    const guest = project(t, 'guest_entity', backend, '', { mvp: true, modules: ['guest_entity_owner.te'] })
    repeat(guest.memory, () => assert.equal(guest.probe(), 1))
  })

  test(backend + ' preserves typed JSON fields, projection, error paths and async ownership on MVP', t => {
    const guest = project(t, 'guest_typed_json', backend, '', { mvp: true })
    repeat(guest.memory, () => {
      assert.equal(guest.codec(), 1)
      assert.equal(guest.errors(), 1)
      assert.equal(guest.projection(), 1)
      for (const mode of [0, 1, 2]) assert.equal(guest.suspended(mode), mode)
    })
  })

  test(backend + ' dispatches generic plugin methods from maps and closures across await on MVP', t => {
    const guest = project(t, 'guest_plugins', backend, '', { mvp: true })
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2, 3]) assert.equal(guest.probe(mode), mode === 0 ? 42 : mode)
    })
  })

  test(backend + ' joins selection tasks and unwinds borrowed array loops across await', t => {
    const guest = project(t, 'guest_join_iteration', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2]) {
        const expected = mode === 0 ? 42 : mode
        assert.equal(guest.joined(mode), expected)
        assert.equal(guest.walked(mode), expected)
      }
    })
  })

  test(backend + ' keeps nested generic awaits, callbacks and loop defers across Err and cancellation', t => {
    const guest = project(t, 'guest_async_control', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2]) assert.equal(guest.exercise(mode), 1)
    })
  })

  test(backend + ' releases borrowed child captures on timeout, success and parent cancellation', t => {
    const guest = project(t, 'guest_borrowed_channel', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1, 2, 3]) assert.equal(guest.borrowed(mode), 1, 'mode ' + mode)
    })
  })

  test(backend + ' retires all captured siblings before a parked or reentrantly cancelled parent', t => {
    const guest = project(t, 'guest_nested_captures', backend)
    repeat(guest.memory, () => {
      for (const mode of [0, 1]) assert.equal(guest.siblings(mode), 1, 'mode ' + mode)
    })
  })

  test(backend + ' cancels owned channel inputs on rejected races and missing or cancelled timers', t => {
    const guest = project(t, 'guest_channel_control', backend)
    repeat(guest.memory, () => {
      assert.equal(guest.choices(), 1)
      assert.equal(guest.rejected(), 1)
      assert.equal(guest.zero(), 1)
      assert.equal(guest.unavailable(), 1)
      assert.equal(guest.simultaneous(), 1)
      for (const mode of [0, 1, 2, 3]) assert.equal(guest.timer(mode), 1)
    })
  })
}
