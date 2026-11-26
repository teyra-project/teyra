'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const Module = require('node:module');
const path = require('node:path');

test('pinned VS Code language client dynamically forwards external watcher create/change/delete and unregisters', () => {
  const originalLoad = Module._load;
  const watchers = [];
  const vscode = {
    CancellationError: class CancellationError extends Error {},
    workspace: {
      createFileSystemWatcher(glob, ignoreCreate, ignoreChange, ignoreDelete) {
        const watcher = {
          glob, ignoreCreate, ignoreChange, ignoreDelete, disposed: false,
          onDidCreate(callback) { this.create = callback; },
          onDidChange(callback) { this.change = callback; },
          onDidDelete(callback) { this.delete = callback; },
          dispose() { this.disposed = true; }
        };
        watchers.push(watcher);
        return watcher;
      }
    }
  };
  Module._load = function(request, parent, isMain) {
    if (request === 'vscode') return vscode;
    return originalLoad.call(this, request, parent, isMain);
  };
  try {
    const languageClientMain = require.resolve('vscode-languageclient/node');
    const {FileSystemWatcherFeature} = require(path.resolve(path.dirname(languageClientMain), '../common/fileSystemWatcher.js'));
    const messages = [];
    const client = {
      protocol2CodeConverter: {asGlobPattern: value => value},
      code2ProtocolConverter: {asUri: value => value}
    };
    const feature = new FileSystemWatcherFeature(client, event => messages.push(event));
    const capabilities = {};
    feature.fillClientCapabilities(capabilities);
    assert.equal(capabilities.workspace.didChangeWatchedFiles.dynamicRegistration, true);
    assert.equal(capabilities.workspace.didChangeWatchedFiles.relativePatternSupport, true);
    const registration = {
      id: 'teyra.external-imports',
      registerOptions: {watchers: [{globPattern: {baseUri: 'file:///outside', pattern: 'dep.te'}, kind: 7}]}
    };
    feature.register(registration);
    assert.equal(watchers.length, 1);
    assert.deepEqual(watchers[0].glob, registration.registerOptions.watchers[0].globPattern);
    const file = 'file:///outside/dep.te';
    watchers[0].create(file); watchers[0].change(file); watchers[0].delete(file);
    assert.deepEqual(messages.map(event => event.type), [1, 2, 3]);
    assert.ok(messages.every(event => event.uri === file));
    feature.unregister(registration.id);
    assert.equal(watchers[0].disposed, true);
  } finally {
    Module._load = originalLoad;
  }
});
