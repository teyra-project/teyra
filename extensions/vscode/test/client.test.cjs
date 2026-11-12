'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const {resolveServer} = require('../src/server.cjs');
test('server paths are explicit, executable, and do not use relative PATH entries', async () => {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), 'veyra-vscode-'));
  try {
    const server = path.join(root, 'veyra-lsp');
    await fs.writeFile(server, ''); await fs.chmod(server, 0o755);
    assert.equal(await resolveServer({extensionPath: root, configured: server}), server);
    await assert.rejects(resolveServer({extensionPath: root, configured: './veyra-lsp'}), /absolute/);
    assert.equal(await resolveServer({extensionPath: root, searchPath: root}), server);
    await assert.rejects(resolveServer({extensionPath: root, searchPath: '.'}), /No native/);
    const bundled = path.join(root, 'server', `${process.platform}-${process.arch}`, 'veyra-lsp');
    await fs.mkdir(path.dirname(bundled), {recursive: true}); await fs.copyFile(server, bundled); await fs.chmod(bundled, 0o755);
    assert.equal(await resolveServer({extensionPath: root, searchPath: root}), bundled);
  } finally { await fs.rm(root, {recursive: true, force: true}); }
});
