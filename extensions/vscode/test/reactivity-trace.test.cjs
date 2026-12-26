'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const {parseTrace, renderTrace, openTrace} = require('../src/reactivity-trace.cjs');

const first = {id:'9007199254740992', parent:'0', unit:'654', name:'send', kind:'event', timeNanos:1, sources:[]};
const next = {id:'9007199254740993', parent:first.id, unit:'2', name:'start', kind:'reaction', timeNanos:99, sources:[first.unit]};
const bytes = (...records) => Buffer.from(JSON.stringify({version:1, dropped:4, records}));

test('trace reader preserves opaque IDs, accepts partial chains and ignores payloads', () => {
  assert.deepEqual(parseTrace(bytes(first, {...next, secret:'hidden'})), {version:1, dropped:4, records:[first, next]});
  assert.deepEqual(parseTrace(bytes(next)).records, [next]);
  assert.deepEqual(parseTrace(bytes()).records, []);
});

test('trace reader enforces capacity, schema and causal order', () => {
  for (const bad of [{id:first.id}, {unit:1}, {kind:'oops'}, {parent:next.id},
    {sources:[null]}, {timeNanos:0}, {timeNanos:-1}, {name:{}}, {id:'18446744073709551616'}]) {
    assert.throws(() => parseTrace(bytes(first, {...next, ...bad})), /record #2/);
  }
  assert.throws(() => parseTrace('[]'), /version 1/);
  assert.throws(() => parseTrace('{'), /JSON/);
  assert.throws(() => parseTrace(Buffer.alloc(16*1024*1024+1)), /16 MiB/);
  assert.throws(() => parseTrace(bytes(...Array(65537).fill(null))), /version 1/);
});

test('trace document renders labels as text and permits only its own script and style', () => {
  const source = bytes({...first, name:'</script><img src=x onerror=alert(1)>\u2028&$&', payload:'private-data'});
  const html = renderTrace(source);
  assert.match(html, /default-src 'none'/);
  assert.equal(html.match(/<\/script>/g).length, 1);
  assert.doesNotMatch(html, /<img|private-data|__TRACE__|__NONCE__|innerHTML/);
  assert.match(html, /\\u003c\/script\\u003e/);
  assert.notEqual(html, renderTrace(source));
});

test('opening a trace is read-only and never opens a panel for an invalid file', async () => {
  const picked = {scheme:'file', path:'/tmp/project/sample.teyra-trace.json'};
  const panels = [];
  const errors = [];
  let data = bytes(first);
  const api = {
    FileType: {File:1}, ViewColumn:{Active:1},
    workspace: {fs: {async stat() {return {type:1, size:data.length};}, async readFile() {return data;}}},
    window: {
      async showOpenDialog() {return [picked];},
      createWebviewPanel(id, title, column, options) {
        const panel = {webview:{}, options, title};
        panels.push(panel);
        return panel;
      },
      showErrorMessage(message) {errors.push(message);}
    }
  };
  await openTrace(api);
  assert.deepEqual(panels[0].options, {enableScripts:true, enableCommandUris:false, localResourceRoots:[]});
  assert.match(panels[0].webview.html, /"name":"send"/);
  data = Buffer.from('invalid');
  await openTrace(api, picked);
  assert.equal(panels.length, 1);
  assert.equal(errors.length, 1);
});
