'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const {nativeAdapter,nativeAdapterWithViews} = require('../src/debug.cjs');
const {Views,parseLayouts,recordLayout,layoutSize,futurePayload,parseType,elementType,displayString,completionReady,completionCancelled} = require('../src/dap-views.cjs');
const {EventEmitter} = require('node:events');
const {contributes} = require('../package.json');

test('debug launch contributes Teyra source breakpoints and backend-neutral parameters', () => {
  assert.deepEqual(contributes.breakpoints, [{language:'teyra'}]);
  const entry = contributes.debuggers.find(debug => debug.type === 'teyra');
  assert.deepEqual(entry.configurationAttributes.launch.required, ['program']);
  assert.equal(entry.initialConfigurations[0].request, 'launch');
});

test('launch requires trust and an executable, and preserves separate GDB arguments', async () => {
  const values = {configured:process.execPath, trusted:true};
  await assert.rejects(nativeAdapter({...values, trusted:false}), /trusted/);
  await assert.rejects(nativeAdapter({...values, backend:'other'}), /lldb or gdb/);
  await assert.rejects(nativeAdapter({...values, configured:path.basename(process.execPath)}), /absolute executable/);
  assert.deepEqual(await nativeAdapter({...values, backend:'gdb'}), {
    command:process.execPath, args:['--nx', '--quiet', '--interpreter=dap']
  });
  assert.deepEqual(await nativeAdapter(values), {command:process.execPath,args:[]});
  await assert.rejects(nativeAdapter({trusted:true, searchPath:'.', platform:'linux'}), /Install lldb-dap/);
});

test('debug views stay behind the native adapter and launch the read-only proxy', async () => {
  const values = {configured:process.execPath, trusted:true, backend:'lldb'};
  const native = await nativeAdapter(values);
  const views = await nativeAdapterWithViews(values);
  assert.equal(views.command, process.execPath);
  assert.match(views.args[0], /dap-views\.cjs$/);
  assert.equal(views.args[1], native.command);
  assert.deepEqual(views.args.slice(2), native.args);
  assert.equal(views.options.env.ELECTRON_RUN_AS_NODE, '1');
  await assert.rejects(nativeAdapterWithViews({...values, trusted:false}), /trusted/);
});

test('record layouts are parsed only from simple concrete struct declarations', () => {
  const layouts = parseLayouts([
    'struct Row { count:int; total:u64; name:string; }',
    'struct Nested { row:Row; flag:bool; }',
    'struct Generic<T> { value:T; }',
    'struct Unionish { a:int; b:u64; }'
  ].join('\n'));
  const row = recordLayout(layouts, 'Row');
  assert.ok(row);
  assert.equal(layoutSize(layouts, 'Row'), 32);
  assert.deepEqual(row.offsets, [0, 8, 16]);
  const nested = recordLayout(layouts, 'Nested');
  assert.ok(nested);
  assert.equal(layoutSize(layouts, 'Nested'), 40);
  assert.deepEqual(nested.offsets, [0, 32]);
  assert.equal(recordLayout(layouts, 'Generic'), null);
  assert.equal(layoutSize(layouts, 'Missing'), null);
});

test('Future and collection type spellings are recognized without guessing layouts', () => {
  assert.equal(futurePayload('Future<int>'), 'int');
  assert.equal(futurePayload('std/tasks.Future<Row>'), 'Row');
  assert.equal(futurePayload('Future'), null);
  assert.equal(parseType('(Future<int>)'), 'Future<int>');
  assert.equal(elementType('Row[]'), 'Row');
  assert.match(displayString(Buffer.from([65, 0, 61, 216, 0, 222])), /A😀/);
  assert.equal(completionReady, 2n);
  assert.equal(completionCancelled, 3n);
});

test('read-only Future and record views decode checked 64-bit cells', async () => {
  const memory = Buffer.alloc(0x6000);
  // Future Shared at 0x1000: completion Ready(Shared<int> at 0x2000).
  memory.writeBigUInt64LE(2n, 0x1000 + 48);
  memory.writeBigUInt64LE(0x2000n, 0x1000 + 56);
  memory.writeInt32LE(7, 0x2000 + 48);
  // Cancelled Future Shared at 0x1800.
  memory.writeBigUInt64LE(3n, 0x1800 + 48);
  // Row[] VArr at 0x3000, element data at 0x4000.
  memory.writeBigUInt64LE(1n, 0x3000);
  memory.writeBigUInt64LE(1n, 0x3000 + 8);
  memory.writeBigUInt64LE(16n, 0x3000 + 16);
  memory.writeBigUInt64LE(0x4000n, 0x3000 + 24);
  memory.writeInt32LE(7, 0x4000);
  memory.writeBigUInt64LE(9n, 0x4000 + 8);
  const child = {stdout:new EventEmitter(), stdin:{write(){}}};
  const views = new Views(child);
  views.readBytes = async (reference, count) => {
    const base = Number(BigInt(reference) - 0n);
    if (base < 0 || base + count > memory.length) return null;
    return memory.subarray(base, base + count);
  };
  views.layouts = parseLayouts('struct Row { count:int; total:u64; }');
  assert.equal(await views.futureSummary('0x1000', 'int'), 'Future<int> (ready: 7)');
  assert.equal(await views.futureSummary('0x1800', 'int'), 'Future<int> (cancelled)');
  assert.equal(await views.collectionSummary('0x3000', 'Row[]'), '[{count=7, total=9}] (length=1)');
  const id = views.syntheticRecordArray('0x3000', 'Row');
  const descriptor = views.synthetic.get(id);
  assert.ok(descriptor);
  const children = await views.syntheticVariables(descriptor);
  assert.equal(children.length, 1);
  assert.equal(children[0].name, '[0]');
  assert.equal(children[0].value, '{count=7, total=9}');
  const fields = await views.syntheticVariables(views.synthetic.get(children[0].variablesReference));
  assert.deepEqual(fields.map(field => field.name), ['count','total']);
  assert.deepEqual(fields.map(field => field.value), ['7','9']);
});
