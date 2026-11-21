'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const {nativeAdapter,nativeAdapterWithViews} = require('../src/debug.cjs');
const {contributes} = require('../package.json');

test('debug launch contributes Veyra source breakpoints and backend-neutral parameters', () => {
  assert.deepEqual(contributes.breakpoints, [{language:'veyra'}]);
  const entry = contributes.debuggers.find(debug => debug.type === 'veyra');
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
