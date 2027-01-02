// Exercise the distributed executable, with no guessed repository location,
// project config, checkout of the book, external client, or network access.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

export function smokeSdk(compiler, cwd) {
  function invoke(args, status = 0, input, env = process.env) {
    const result = spawnSync(compiler, ['sdk', ...args], {
      cwd, env, input, encoding: 'utf8', timeout: 30000, maxBuffer: 4 * 1024 * 1024,
    });
    if (result.error) throw result.error;
    assert.equal(result.status, status, [args.join(' '), result.stderr, result.stdout.slice(0, 180)].join('\n'));
    assert.equal(result.stderr, '');
    return result.stdout;
  }
  const query = (args, status, env) => JSON.parse(invoke([...args, '--json'], status, undefined, env));
  const ref = 'std/ui/kit/virtual#VirtualList';
  const search = query(['search', 'виртуальный список', '--lang', 'ru', '--limit', '1']);
  assert.equal(search.results[0].ref, ref);
  assert.match(search.revision, /^[a-f0-9]{40}$/);
  assert.equal(search.nextOffset, 1);
  assert.equal(query(['search', 'virtual', 'list', '--limit', '1', '--offset', '1']).offset, 1);
  for (const [task, expected] of [
    ['Как прочитать файл?', 'std/fs#readText'],
    ['HTTP request', 'std/net#fetch'],
    ['запрос HTTPS', 'std/net#fetchHttps'],
    ['WebSocket', 'std/net/websocket'],
    ['проверить форму', 'std/forms#Form.validate'],
  ]) {
    assert.equal(query(['search', task, '--limit', '1']).results[0].ref, expected, task);
  }
  const local = query(['examples', 'std/net#fetch', '--limit', '1']).results[0];
  assert.equal(local.kind, 'snippet');
  assert.match(local.code, /await fetch\(&request\)/);
  assert.match(local.appendForCheck, /fn main\(/);
  const overloaded = 'std/forms#Field.bind';
  assert.equal(query(['search', overloaded]).total, 1);
  assert.ok(query(['inspect', overloaded]).total > 1);
  assert.equal(query(['examples', 'std/forms#Field', '--limit', '1']).results[0].ref, 'std/forms#field');
  const inspection = query(['inspect', ref, '--target', 'ios']);
  const [list] = inspection.results;
  assert.equal(list.import, 'import { VirtualList } from "std/ui/kit/virtual";');
  assert.match(list.signature, /rowHeight: float/);
  assert.ok(list.targets.includes('ios-aarch64'));
  assert.ok(query(['inspect', 'std/ui/styles#style']).results[0].syntax.groups.Button);
  const wasm = 'std/interop/wasm/runtime#WasmModule.startCall';
  const tasks = query(['examples', wasm, '--lang', 'en']);
  const hasTask = tasks.results.some(({ kind, code }) =>
    kind === 'snippet' && code.includes('.startCall(') && code.includes('.poll()'));
  assert.ok(hasTask, 'Missing the checked asynchronous Wasm application example');
  const samples = query(['examples', ref + '.build']).results;
  assert.equal(samples[0].kind, 'scenario');
  assert.match(samples[0].code, /new VirtualList/);
  assert.equal(samples[1].kind, 'typecheck');
  assert.match(samples[1].code, /fn main\(\) \{\}/);
  assert.deepEqual(query(['inspect', 'native/android/JNI', '--target', 'macos'], 1).results, []);
  assert.ok(query(['inspect', 'std/ui#doesNotExist'], 1).results.length === 0);
  assert.ok(query(['examples', 'std/app', '--limit', '999999999999999999'], 2).error);
  assert.ok(query(['inspect', 'std/app', '--target', 'no-such-target'], 2).error);
  assert.ok(query(['inspect', ref], 2, { ...process.env, TEYRA_STD_SOURCE_DIR: cwd }).error);

  const request = (id, method, params) => JSON.stringify({ jsonrpc: '2.0', id, method, params });
  const info = { name: 'teyra-smoke', version: '1' };
  const input = [
    request(1, 'initialize', { protocolVersion: '2025-11-25', capabilities: {}, clientInfo: info }),
    request(undefined, 'notifications/initialized'),
    request(2, 'tools/list'),
    request('inspect', 'tools/call', { name: 'teyra_sdk_inspect', arguments: { query: ref, target: 'ios' } }),
    request(4, 'tools/call', { name: 'teyra_sdk_examples', arguments: { query: ref + '.build' } }),
    request(5, 'tools/call', { name: 'teyra_sdk_search', arguments: { query: 'виртуальный список', lang: 'ru', limit: 1 } }),
    request(6, 'ping'),
  ].join('\n') + '\n';
  const replies = invoke(['mcp', '--stdio'], 0, input).trimEnd().split('\n').map(line => JSON.parse(line));
  assert.deepEqual(replies.map(r => r.id), [1, 2, 'inspect', 4, 5, 6]);
  assert.equal(replies[0].result.protocolVersion, '2025-11-25');
  assert.equal(replies[1].result.tools.length, 3);
  assert.ok(replies[1].result.tools.every(t => t.annotations.readOnlyHint && !t.annotations.openWorldHint));
  const answer = index => {
    const reply = replies[index];
    assert.equal(reply.result.isError, false);
    assert.equal(reply.result.content.length, 1);
    return JSON.parse(reply.result.content[0].text);
  };
  assert.deepEqual(answer(2), inspection);
  assert.deepEqual(answer(3).results, samples);
  assert.deepEqual(answer(4), search);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (process.argv.length !== 3) throw new Error('Usage: node tools/release/sdk-smoke.mjs <compiler>');
  smokeSdk(resolve(process.argv[2]), process.cwd());
  console.log('Offline SDK CLI and MCP checks passed');
}
