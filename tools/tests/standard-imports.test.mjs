// Exercise a fresh project through the executable, without a source checkout.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';

const compiler = resolve(process.env.TEYRA || 'build/teyra' + (process.platform === 'win32' ? '.exe' : ''));

test('a project resolves only the current SDK paths and check never edits imports', t => {
  const cwd = mkdtempSync(join(tmpdir(), 'teyra import test-'));
  t.after(() => rmSync(cwd, { recursive: true, force: true }));
  const file = join(cwd, 'main.te');
  for (const [path, status] of [['std/router/host', 0], ['std/router_host_sync', 1]]) {
    const input = 'import { hostSync } from "' + path + '";\nfn main() { const state = hostSync(u64(1)); }\n';
    writeFileSync(file, input);
    const result = spawnSync(compiler, ['check', 'main.te'], { cwd, encoding: 'utf8', timeout: 60000 });
    assert.ifError(result.error);
    const output = result.stdout + result.stderr;
    assert.equal(result.status, status, output);
    if (status) assert.match(output, /unknown standard module 'std\/router_host_sync'/);
    assert.equal(readFileSync(file, 'utf8'), input);
  }
});

test('an SDK overlay uses its own dependencies without loading the whole catalog', t => {
  const host = { darwin: 'macos', linux: 'linux', win32: 'windows' }[process.platform];
  if (!host) return t.skip('no host target');
  const cwd = mkdtempSync(join(tmpdir(), 'teyra overlay graph-'));
  t.after(() => rmSync(cwd, { recursive: true, force: true }));
  const manifest = join(cwd, 'manifest.json');
  const module = { path: 'std/dev/widget', source: 'dev/widget/index.te', targets: [host], exports: ['width'] };
  mkdirSync(join(cwd, 'dev/widget'), { recursive: true });
  writeFileSync(manifest, JSON.stringify({ version: 1, modules: [module] }));
  writeFileSync(join(cwd, module.source), 'import { absFloat } from "std/math";\nexport fn width(): float => absFloat(-1.0);\n');
  // Ordinary source files count toward the graph limit. Unused SDK files
  // must not consume those slots even when the user adds a private module.
  let main = 'import { width } from "std/dev/widget";\n';
  for (let i = 0; i < 8; i++) {
    writeFileSync(join(cwd, 'unit' + i + '.te'), 'export const k' + i + ' = ' + i + ';\n');
    main += 'import { k' + i + ' } from "./unit' + i + '";\n';
  }
  writeFileSync(join(cwd, 'main.te'), main + 'fn main(): int => int(width()) - k1;\n');
  const env = { ...process.env, TEYRA_STD_MANIFEST: manifest, TEYRA_BUILD_WORKER: '0' };
  delete env.TEYRA_STD_SOURCE_DIR;
  delete env.TEYRA_STD_BUNDLE;
  const check = () => spawnSync(compiler, ['check', 'main.te'], { cwd, encoding: 'utf8', env, timeout: 60000 });
  const valid = check();
  assert.ifError(valid.error);
  assert.equal(valid.status, 0, valid.stdout + valid.stderr);
  writeFileSync(join(cwd, module.source), 'export fn badName(): float => 1.0;\n');
  const invalid = check();
  assert.ifError(invalid.error);
  assert.equal(invalid.status, 1);
  assert.match(invalid.stdout + invalid.stderr, /export/i);
});
