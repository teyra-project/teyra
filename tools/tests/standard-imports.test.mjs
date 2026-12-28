// End-to-end coverage of the compiler as installed. Test in a fresh project
// with no SDK checkout, no catalog files and no dependency on the host target.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { linkSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';

const compiler = resolve(process.env.TEYRA || 'build/teyra' + (process.platform === 'win32' ? '.exe' : ''));

function project(t) {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra import test-'));
  t.after(() => rmSync(cwd, { recursive: true, force: true }));
  const run = (status, ...args) => {
    const result = spawnSync(compiler, args, { cwd, encoding: 'utf8', timeout: 60000 });
    assert.ifError(result.error);
    assert.equal(result.status, status, result.stdout + result.stderr);
    return result.stdout + result.stderr;
  };
  const migrate = (status, ...args) => run(status, 'migrate', 'std', ...args);
  return { cwd, run, migrate };
}

test('migrate std offers an exact fix, previews it and leaves a buildable project', t => {
  const { cwd, run, migrate } = project(t);
  const main = join(cwd, 'main.te');
  const input = 'import { hostSync } from "std/router_host_sync";\nfn main() { const state = hostSync(u64(1)); }\n';
  writeFileSync(main, input);
  assert.match(run(1, 'check', 'main.te'), /moved to 'std\/router\/host'.*migrate std --check/);
  assert.match(migrate(1, '--check', 'main.te'), /std\/router_host_sync -> std\/router\/host/);
  assert.equal(readFileSync(main, 'utf8'), input);
  migrate(0, '.');
  assert.equal(readFileSync(main, 'utf8'), input.replace('router_host_sync', 'router/host'));
  run(0, 'check', 'main.te');
  migrate(0, '.', '--check');
  migrate(0, '.');
  assert.equal(readFileSync(main, 'utf8'), input.replace('router_host_sync', 'router/host'));
});

test('only module paths change, including inactive targets, re-exports and item macros', t => {
  const { cwd, migrate } = project(t);
  const dir = join(cwd, 'src');
  mkdirSync(dir);
  const source = join(dir, 'импорт.te');
  const contents = (loop, apple, windows, docs) => [
    '// 🌿 import { IoLoop } from "std/io_loop";',
    'import {',
    '    IoLoop as Loop',
    "} /* выбор */ from '" + loop + "';",
    '@cfg(os == "macos") { export { TcpListener } from "' + apple + '"; }',
    'else { import * as tcp from "' + windows + '"; }',
    'macro items common() { import { DocsOptions } from "' + docs + '"; }',
    'import asset from "std/app_docs" with { type: "text" };',
    'import native fn demo(): void from "std/app_docs";',
    'import { Other } from "./std/app_docs";',
    'import { Other } from "std/app_docs_extra";',
    'const tutorial = "std/io_loop";',
    'fn view(): Node => <Label text="std/app_docs" />;',
    ''
  ].join('\r\n');
  writeFileSync(source, contents('std/io_loop', 'std/tcp_server.macos', 'std/tcp_server.windows', 'std/app_docs'));
  const ignored = ['.teyra', 'dist', 'build', 'bin', 'target', 'vendor', 'node_modules', 'third_party'];
  for (const name of ignored) {
    mkdirSync(join(dir, name));
    writeFileSync(join(dir, name, 'external.te'), 'import { IoLoop } from "std/io_loop";');
  }
  migrate(0, '.');
  assert.equal(readFileSync(source, 'utf8'),
    contents('std/io/loop', 'std/net/tcp/server/macos', 'std/net/tcp/server/windows', 'std/app/docs'));
  for (const name of ignored) {
    assert.equal(readFileSync(join(dir, name, 'external.te'), 'utf8'), 'import { IoLoop } from "std/io_loop";');
  }
});

test('bad input cannot trigger a partial rewrite or write through a link', t => {
  const { cwd, migrate } = project(t);
  const file = join(cwd, 'a.te');
  const input = 'import { IoLoop } from "std/io_loop";';
  writeFileSync(file, input);
  writeFileSync(join(cwd, 'b.te'), input + ' fn broken(');
  migrate(1, '.');
  assert.equal(readFileSync(file, 'utf8'), input);
  for (const args of [[], ['--check'], ['--unknown', '.'], ['.', 'a.te']]) {
    assert.match(migrate(1, ...args), /usage:/i);
  }
  if (process.platform !== 'win32') {
    symlinkSync(file, join(cwd, 'alias.te'));
    migrate(1, 'alias.te');
    linkSync(file, join(cwd, 'hard.te'));
    migrate(1, 'a.te');
  }
  assert.equal(readFileSync(file, 'utf8'), input);
});
