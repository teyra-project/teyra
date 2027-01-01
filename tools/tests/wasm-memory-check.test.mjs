import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import test from 'node:test'

const compiler = process.env.TEYRA || 'teyra'
const fixture = readFileSync(new URL('../../compiler/tests/fixtures/wasm/guest_memory_check.te', import.meta.url), 'utf8')
const backends = process.env.TEST_WASM_BACKEND ? [process.env.TEST_WASM_BACKEND] : ['llvm', 'direct']

function project(t, backend, source, mvp, flags = []) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra-wasm-checks-'))
  t.after(() => rmSync(cwd, { recursive: true, force: true }))
  const env = { ...process.env, TEYRA_BUILD_WORKER: '0' }
  if (backend === 'direct') env.TEYRA_CLANG = join(cwd, 'clang-is-absent')
  writeFileSync(join(cwd, 'main.te'), source)
  const path = join(cwd, 'guest.wasm')
  function build(checked, reject = false) {
    const args = ['build', 'main.te', '--lib', '--prod', '--target', 'wasm32-unknown-unknown',
      '--wasm-backend', backend, '-o', 'guest.wasm']
    args.push(...flags)
    if (mvp) args.push('--wasm-features', 'none')
    if (checked) args.push('--memory-check')
    const p = spawnSync(compiler, args, { cwd, env, encoding: 'utf8', timeout: 90000 })
    assert.equal(p.status, reject ? 1 : 0, p.error?.message ?? p.stdout + p.stderr)
    if (reject) {
      assert.match(p.stderr, /allocation-check APIs require --memory-check/)
      return
    }
    if (process.env.WASM_TOOLS) {
      execFileSync(process.env.WASM_TOOLS, mvp ? ['validate', '--features=mvp', path] : ['validate', path])
    }
    const bytes = readFileSync(path)
    const module = new WebAssembly.Module(bytes)
    assert.deepEqual(WebAssembly.Module.imports(module), [])
    return { bytes, fresh: () => new WebAssembly.Instance(module).exports }
  }
  return { path, build }
}

const counts = e => [e.total(), e.live(), e.strings(), e.arrays()]

for (const backend of backends) {
  for (const mvp of [true, false]) {
    test(backend + ' keeps memory checks per instance across exports, tasks and cancellation ' + (mvp ? 'MVP' : 'default'), t => {
      const { build, path } = project(t, backend, fixture, mvp)
      const { bytes, fresh } = build(true)
      if (mvp) {
        assert.deepEqual(build(true).bytes, bytes)
        build(false, true)
        assert.deepEqual(readFileSync(path), bytes)
      }
      const e = fresh()
      const independent = fresh()
      assert.deepEqual(counts(e), [0n, 0n, 0n, 0n])
      assert.equal(e.scalar(41), 42)
      assert.equal(e.allocate(4), 9)
      assert.ok(e.total() > 0n)
      assert.equal(e.live(), 0n)
      assert.equal(e.texts(12), 6)
      assert.equal(e.values(12), 1)
      assert.deepEqual([e.strings(), e.arrays()], [1n, 1n])
      assert.equal(e.live(), 0n)
      const before = e.total()
      assert.equal(e.task(0), 42)
      assert.equal(e.task(1), 1)
      assert.ok(e.total() > before)
      const initial = e.memory.buffer.byteLength
      const live = e.live()
      if (backend === 'llvm') assert.equal(live, 0n)
      for (let i = 0; i < 1001; ++i) {
        assert.equal(e.allocate(i), 2 * i + 1)
        assert.equal(e.task(i % 2), i % 2 ? 1 : 42)
        assert.equal(e.live(), live)
      }
      assert.equal(e.memory.buffer.byteLength, initial)
      assert.deepEqual(counts(independent), [0n, 0n, 0n, 0n])

      for (const kind of [0, 1, 2]) {
        const guarded = fresh()
        guarded.enter(kind)
        guarded.enter(kind)
        guarded.leave(kind)
        assert.equal(guarded.scalar(41), 42)
        assert.deepEqual(counts(guarded), [0n, 0n, 0n, 0n])
        assert.equal(independent.allocate(2), 5)
        const action = [guarded.allocate, guarded.texts, guarded.values][kind]
        assert.throws(() => action(12), WebAssembly.RuntimeError)
        const balanced = fresh()
        balanced.enter(kind)
        balanced.enter(kind)
        balanced.leave(kind)
        balanced.leave(kind)
        assert.equal(balanced.allocate(4), 9)
        assert.throws(() => balanced.leave(kind), WebAssembly.RuntimeError)
      }
    })
  }

  test(backend + ' supports allocation queries without a heap and rejects them without the flag', t => {
    const source = 'import { allocationCount } from "std/testing";\n' +
      'export native fn count(): u64 => allocationCount();\n'
    const { build } = project(t, backend, source, true)
    build(false, true)
    assert.equal(build(true).fresh().count(), 0n)
  })
}

if (backends.includes('direct')) {
  for (const mvp of [true, false]) {
    test('direct uses stable tags, typed keys and empty callbacks without allocating ' + (mvp ? 'MVP' : 'default'), t => {
      const source = `
      import { allocationCount, liveAllocationCount, beginNoAllocations, endNoAllocations } from "std/testing";
      import { Context } from "std/context";
      import { Step, spawnStep, runReady } from "std/tasks";
      enum Mode { Ready, Closed }
      fn check(items: &string[]) {
          if items.length != 2 || items[1] != "guest" { panic("stale context"); }
      }
      fn swap(old: &string[]) {
          if !Context<string[]>.typed().set(["new"]) { panic("lost context"); }
          check(old);
      }
      fn shadow(old: &string[]) {
          const ctx = Context<string[]>.typed();
          const size = ctx.with(["inner"], () => Context<string[]>.typed().require().length);
          if size != 1 { panic("inner context"); }
          check(old);
      }
      fn verify() {
          if !Context<string[]>.typed().inspect(check) { panic("lost active cell"); }
      }
      fn testKeys(sync: int): int {
          beginNoAllocations();
          let tag = Mode.Ready;
          for (let i = 0; i < 9; i += 1) {
              tag = tag == Mode.Ready ? Mode.Closed : Mode.Ready;
              if Context<int>.typed().has() != (sync == 0)
                  || Context<int>.typedLocal().has() != (sync == 1)
                  || Context<int>.typedSync().has() != (sync == 2) { panic("key alias"); }
          }
          endNoAllocations();
          return tag == Mode.Closed ? 10 : -1;
      }
      fn exercise(): int {
          const task = spawnStep(() => Step.Pending);
          task.onFinish(verify);
          const _ = runReady(1);
          beginNoAllocations();
          verify();
          if !task.cancel() { panic("lost task"); }
          endNoAllocations();
          const ctx = Context<string[]>.typed();
          if !ctx.inspect(shadow) || !ctx.set(["new"]) { return -2; }
          return ctx.require().length;
      }
      export native fn total(): u64 => allocationCount();
      export native fn live(): u64 => liveAllocationCount();
      export native fn keys(): int {
          const a = Context<int>.typed().with(1, () => testKeys(0));
          const b = Context<int>.typedLocal().with(2, () => testKeys(1));
          const c = Context<int>.typedSync().with(3, () => testKeys(2));
          return a + b + c;
      }
      export native fn writeDuringRead(): int {
          const ctx = Context<string[]>.typed();
          return ctx.with(["hello", "guest"], () => ctx.inspect(swap) ? 1 : -1);
      }
      export native fn checkTasks(): int {
          const ctx = Context<string[]>.typed();
          if ctx.inspect(check) || ctx.has() { return -1; }
          return ctx.with(["hello", "guest"], exercise);
      }`
      const e = project(t, 'direct', source, mvp).build(true).fresh()
      for (let i = 0; i < 100; ++i) {
        assert.equal(e.keys(), 30)
        assert.equal(e.checkTasks(), 1)
        assert.equal(e.live(), 0n)
      }
      assert.ok(e.total() > 0n)
      assert.throws(() => e.writeDuringRead(), WebAssembly.RuntimeError)
    })
  }

  test('direct gives required literal storage priority over cached tag words', t => {
    const size = (1048576 - 8 - 24) / 2
    const source = `
    enum Mode { On, Off }
    export native fn length(enabled: int): int {
        const mode = enabled == 1 ? Mode.On : Mode.Off;
        return mode == Mode.On ? "${'a'.repeat(size)}".length : 0;
    }`
    const instance = project(t, 'direct', source, true, ['--wasm-primary-bytes', '2097152']).build(true).fresh()
    assert.equal(instance.length(0), 0)
    assert.equal(instance.length(1), size)
  })

  test('direct counts physical detaches and distinguishes raw ABI buffers from managed values', t => {
    const source = `
    import { allocationCount, liveAllocationCount, arrayCloneCount, stringCloneCount } from "std/testing";
    import { clone } from "std/memory";
    export native fn total(): u64 => allocationCount();
    export native fn live(): u64 => liveAllocationCount();
    export native fn strings(): u64 => stringCloneCount();
    export native fn arrays(): u64 => arrayCloneCount();
    export native fn echo(value: string): string => value;
    fn edit(n: int): int {
        let original = [[n, n + 1]];
        const shared = clone(original);
        if original[0][0] != shared[0][0] { return -1; }
        original[0][0] += 1;
        return original[0][0] - shared[0][0];
    }
    export native fn repeat(n: int): int {
        const base = liveAllocationCount();
        for (let i = 0; i < n; i += 1) {
            if edit(i) != 1 || liveAllocationCount() != base { return -1; }
        }
        return n;
    }
    `
    const { fresh } = project(t, 'direct', source, true).build(true)
    const e = fresh()
    assert.equal(e.repeat(250), 250)
    assert.equal(e.arrays(), 500n)
    assert.equal(e.live(), 0n)
    const before = e.total()
    const ptr = e.cabi_realloc(0, 0, 1, 2)
    new Uint8Array(e.memory.buffer).set([65, 66], ptr)
    const result = e.echo(ptr, 2)
    const [p, n] = new Uint32Array(e.memory.buffer, result, 2)
    assert.equal(Buffer.from(e.memory.buffer, p, n).toString(), 'AB')
    e.cabi_post_echo(result)
    assert.equal(e.strings(), 0n)
    assert.equal(e.total() - before, 1n)
    assert.equal(e.live(), 0n)
  })
}

if (backends.includes('llvm')) {
  test('llvm checks recursive array copies in the guest work queue and excludes literal creation from clone counts', t => {
    const source = `
    import { allocationCount, liveAllocationCount, stringCloneCount, arrayCloneCount,
        beginNoStringClones, endNoStringClones, beginNoArrayClones } from "std/testing";
    import { clone } from "std/memory";
    struct Tree { label: string; children: Tree[]; }
    export native fn total(): u64 => allocationCount();
    export native fn live(): u64 => liveAllocationCount();
    export native fn strings(): u64 => stringCloneCount();
    export native fn arrays(): u64 => arrayCloneCount();
    export native fn copyTree(deny: int): int {
        beginNoStringClones();
        const tree = new Tree { label: "root", children: [new Tree { label: "leaf", children: [] }] };
        endNoStringClones();
        if deny == 1 { beginNoArrayClones(); }
        let copy = clone(tree);
        copy.children[0].label = "changed";
        return copy.children[0].label.length - tree.children[0].label.length;
    }
    `
    const { fresh } = project(t, 'llvm', source, true).build(true)
    const e = fresh()
    assert.equal(e.copyTree(0), 3)
    assert.ok(e.total() > 0n)
    assert.equal(e.live(), 0n)
    assert.deepEqual([e.strings(), e.arrays()], [2n, 2n])
    assert.throws(() => fresh().copyTree(1), WebAssembly.RuntimeError)
  })
}
