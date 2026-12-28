// Exercise a fresh project through the executable, without a source checkout.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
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
