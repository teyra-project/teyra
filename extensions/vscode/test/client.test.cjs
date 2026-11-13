'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const {resolveServer} = require('../src/server.cjs');
const {createWatchers, disposeWatchers, sourcePattern, metadataPatterns} = require('../src/watchers.cjs');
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

test('workspace metadata create/change/delete events are watched for every workspace folder', () => {
  class RelativePattern {
    constructor(base, pattern) { this.base = base; this.pattern = pattern; }
  }
  const folders = [{uri: {fsPath: '/workspace/a'}}, {uri: {fsPath: '/workspace/b'}}];
  const created = [];
  const workspace = {
    workspaceFolders: folders,
    createFileSystemWatcher(glob) {
      const watcher = {glob, disposed: false, dispose() { this.disposed = true; }};
      created.push(watcher);
      return watcher;
    }
  };
  const watchers = createWatchers(workspace, RelativePattern);
  assert.equal(watchers.length, 1 + folders.length * metadataPatterns.length);
  assert.equal(watchers[0].glob, sourcePattern);
  for (const folder of folders) {
    for (const pattern of metadataPatterns) {
      assert.ok(watchers.some(watcher => watcher.glob instanceof RelativePattern && watcher.glob.base === folder && watcher.glob.pattern === pattern));
    }
  }
  // A VS Code FileSystemWatcher delivers each of these three event kinds to
  // LanguageClient; registering the metadata watcher makes create/change/delete
  // all flow through workspace/didChangeWatchedFiles.
  for (const watcher of watchers.slice(1)) {
    assert.equal(typeof watcher.dispose, 'function');
    assert.equal(watcher.glob.pattern === '**/veyra.json' || watcher.glob.pattern === '**/veyra.lock', true);
  }
  disposeWatchers(watchers);
  assert.ok(created.every(watcher => watcher.disposed));
});

test('partial workspace watcher registration disposes watchers already created', () => {
  let created;
  const workspace = {
    workspaceFolders: [{uri: {fsPath: '/workspace'}}],
    createFileSystemWatcher(glob) {
      if (glob instanceof Object && glob.pattern === '**/veyra.lock') throw new Error('watch registration failed');
      const watcher = {glob, disposed: false, dispose() { this.disposed = true; }};
      (created ||= []).push(watcher);
      return watcher;
    }
  };
  assert.throws(() => createWatchers(workspace, class RelativePattern { constructor(base, pattern) { this.base = base; this.pattern = pattern; } }), /watch registration failed/);
  assert.ok(created.length >= 2);
  assert.ok(created.every(watcher => watcher.disposed));
});
