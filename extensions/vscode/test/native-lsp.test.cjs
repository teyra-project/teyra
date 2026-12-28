'use strict';

// Set TEYRA_LSP_SERVER to exercise the actual stdio transport and its checker.
const assert = require('node:assert/strict');
const {spawn} = require('node:child_process');
const {once} = require('node:events');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const {test} = require('node:test');
const {setTimeout: delay} = require('node:timers/promises');
const {pathToFileURL} = require('node:url');

const server = process.env.TEYRA_LSP_SERVER;
test('native LSP keeps workspace search and target selection across save and reopen', {
  skip: !server, timeout: 60000
}, async t => {
  const {createMessageConnection, StreamMessageReader, StreamMessageWriter} = require('vscode-jsonrpc/node');
  const root = await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(), 'teyra-lsp-')));
  const main = path.join(root, 'main.te');
  const uri = pathToFileURL(main).href;
  const text = 'import {value} from "./lib"; fn consume():int=>value(); fn main():int=>consume();';
  const source = {uri, languageId: 'teyra', version: 1, text};
  const call = {textDocument: {uri}, position: {line: 0, character: text.indexOf('value()')}};
  t.after(() => fs.rm(root, {recursive: true, force: true}));
  await fs.writeFile(main, text);
  await fs.writeFile(path.join(root, 'lib.windows.te'), 'export fn value():int=>9;');
  await fs.writeFile(path.join(root, 'lib.macos.te'), 'export fn value():int=>7;');

  const child = spawn(path.resolve(server), ['--stdio'], {cwd: root, stdio: ['pipe', 'pipe', 'inherit']});
  const exited = once(child, 'exit');
  const rpc = createMessageConnection(new StreamMessageReader(child.stdout), new StreamMessageWriter(child.stdin));
  t.after(async () => {
    rpc.dispose();
    if (child.exitCode === null && child.signalCode === null) child.kill();
    await exited;
  });
  rpc.listen();
  await rpc.sendRequest('initialize', {rootUri: pathToFileURL(root).href, capabilities: {}});
  await rpc.sendNotification('initialized', {});
  const select = target => rpc.sendNotification('workspace/didChangeConfiguration', {settings: {teyra: {target}}});
  const check = async target => {
    await rpc.sendNotification('textDocument/didOpen', {textDocument: source});
    const definition = await rpc.sendRequest('textDocument/definition', call);
    assert.equal(definition.uri, pathToFileURL(path.join(root, 'lib.' + target + '.te')).href);
    const references = await rpc.sendRequest('textDocument/references', {...call, context: {includeDeclaration: true}});
    assert.ok(references.some(location => location.uri === definition.uri));
    assert.ok(references.some(location => location.uri === uri));
  };

  await select('windows');
  await check('windows');
  await rpc.sendNotification('textDocument/didSave', {textDocument: {uri}});
  const symbols = rpc.sendRequest('workspace/symbol', {query: 'consume'});
  const sibling = pathToFileURL(path.join(root, 'lib.windows.te')).href;
  await rpc.sendNotification('workspace/didChangeWatchedFiles', {changes: [{uri: sibling, type: 2}]});
  assert.ok((await symbols).some(item => item.name === 'consume' && item.location.uri === uri));
  await rpc.sendNotification('textDocument/didClose', {textDocument: {uri}});
  await select('macos');
  // Include the grace period for releasing the last project's worker.
  await delay(2200);
  await check('macos');
  await checkSaveNotifications(rpc, root, uri);
  await checkCallbackEdits(rpc, uri);
  await checkSdkPaths(rpc, uri);
  await rpc.sendRequest('shutdown');
  await rpc.sendNotification('exit');
  assert.deepEqual(await exited, [0, null]);
});


// A file watcher can report a synchronized document long after didSave.
// A burst of these events must not starve a running check. A mixed batch
// containing a closed import still invalidates the project.
async function checkSaveNotifications(rpc, root, uri) {
  const dependency = path.join(root, 'lib.macos.te');
  const open = {uri, type: 2};
  const closed = {uri: pathToFileURL(dependency).href, type: 2};
  const notify = changes => rpc.sendNotification('workspace/didChangeWatchedFiles', {changes});

  async function observe(expectError, change) {
    let matched = false;
    const listener = rpc.onNotification('textDocument/publishDiagnostics', event => {
      if (event.uri === uri && event.version === 1) {
        const errors = event.diagnostics.filter(d => d.severity === 1);
        matched = expectError ? errors.some(d => d.message.includes('incompatible type')) : !errors.length;
      }
    });
    try {
      await change();
      const deadline = Date.now() + 20000;
      while (!matched && Date.now() < deadline) {
        await notify([open]);
        await delay(15);
      }
      assert.ok(matched, 'checks must finish during notifications for an open document');
    } finally {
      listener.dispose();
    }
  }

  await fs.writeFile(dependency, 'export fn value():bool=>true;');
  await observe(true, () => notify([open, closed]));
  await fs.writeFile(dependency, 'export fn value():int=>7;');
  await observe(false, () => notify([closed, open]));
}

// Use the foreground and checker together. The temporary completion after
// an unfinished dot must not become a checked overlay or a later diagnostic.
async function checkCallbackEdits(rpc, uri) {
  const prefix = 'struct Row { amount:int; } fn read(cb:fn(Row):int):int=>cb(new Row{amount:7}); ' +
    'fn main():int=>read(item=>item.';
  const change = (version, member) => rpc.sendNotification('textDocument/didChange', {
    textDocument: {uri, version}, contentChanges: [{text: prefix + member + ');'}]
  });
  const query = (method, offset) => rpc.sendRequest('textDocument/' + method, {
    textDocument: {uri}, position: {line: 0, character: prefix.length + offset}
  });
  const results = new Map();
  const listener = rpc.onNotification('textDocument/publishDiagnostics', params => {
    if (params.uri === uri) results.set(params.version, params.diagnostics.filter(d => d.severity === 1));
  });
  const diagnostics = async version => {
    const deadline = Date.now() + 15000;
    while (!results.has(version) && Date.now() < deadline) await delay(10);
    assert.ok(results.has(version), 'missing callback diagnostics for version ' + version);
    return results.get(version);
  };
  try {
    await change(2, '');
    const list = await query('completion', 0);
    assert.ok((list.items || list).some(item => item.label === 'amount'));
    await change(3, 'absent');
    const errors = await diagnostics(3);
    assert.ok(errors.some(d => d.message.includes('absent')));
    await change(4, 'stillAbsent');
    await change(5, 'amount');
    const hover = await query('hover', 2);
    assert.match(JSON.stringify(hover.contents), /amount: int/);
    const definition = await query('definition', 2);
    assert.equal(definition.uri, uri);
    assert.equal(definition.range.start.character, prefix.indexOf('amount:'));
    assert.deepEqual(await diagnostics(5), []);
  } finally {
    listener.dispose();
  }
}

async function checkSdkPaths(rpc, uri) {
  const change = (version, text) => rpc.sendNotification('textDocument/didChange', {
    textDocument: {uri, version}, contentChanges: [{text}]
  });
  const query = (method, character) => rpc.sendRequest('textDocument/' + method, {
    textDocument: {uri}, position: {line: 0, character}
  });
  const prefix = 'import { hostSync } from "std/router';
  await change(6, prefix);
  const matches = await query('completion', prefix.length);
  const labels = (matches.items || matches).map(item => item.label);
  assert.ok(labels.includes('std/router/host'), 'nested module path completion');
  assert.ok(!labels.includes('std/router_host_sync'), 'obsolete module was suggested');

  const code = prefix + '/host"; fn main() { const state = hostSync(u64(1)); }';
  await change(7, code);
  const path = await query('definition', code.indexOf('/host') + 2);
  assert.match(path.uri, /\/std\/router\/host\.te$/);
  const cursor = code.indexOf('hostSync(') + 2;
  assert.equal((await query('definition', cursor)).uri, path.uri);
  assert.match(JSON.stringify((await query('hover', cursor)).contents), /hostSync/);
}
