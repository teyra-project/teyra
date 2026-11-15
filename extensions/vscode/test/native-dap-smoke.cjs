'use strict';
// Run directly against a native adapter and a locally built Veyra executable.
const {spawn} = require('node:child_process');
const assert = require('node:assert/strict');
const {nativeAdapter} = require('../src/debug.cjs');

async function run([backend, program, source, line, expectedName, expectedValue]) {
  if (!expectedValue) throw new Error('expected backend, program, source, line, variable, value');
  const {command, args} = await nativeAdapter({backend, configured:process.env.VEYRA_DAP, trusted:true});
  const child = spawn(command, args, {stdio:['pipe','pipe','inherit']});
  let buffered = Buffer.alloc(0), sequence = 1;
  const requests = new Map(), events = new Map(), queued = [];
  const deadline = setTimeout(() => child.kill(), 30000);
  function fail(error) {
    for (const entry of [...requests.values(), ...events.values()]) entry.reject(error);
    requests.clear(); events.clear();
  }
  child.on('error', fail);
  child.on('exit', (code, signal) => fail(new Error('adapter exited: ' + (signal || code))));
  child.stdin.on('error', fail);
  child.stdout.on('data', chunk => {
    buffered = Buffer.concat([buffered, chunk]);
    while (true) {
      const head = buffered.indexOf('\r\n\r\n');
      if (head < 0) return;
      const length = Number(/Content-Length:\s*(\d+)/i.exec(buffered.toString('ascii', 0, head))?.[1]);
      if (!Number.isSafeInteger(length) || length < 0 || length > 8 * 1024 * 1024) {
        fail(new Error('invalid DAP frame length')); child.kill(); return;
      }
      const end = head + 4 + length;
      if (buffered.length < end) return;
      const message = JSON.parse(buffered.toString('utf8', head + 4, end));
      buffered = buffered.subarray(end);
      if (message.type === 'response') {
        const target = requests.get(message.request_seq); requests.delete(message.request_seq);
        if (target) {
          if (message.success) target.resolve(message.body);
          else target.reject(new Error(message.command + ': ' + JSON.stringify(message)));
        }
      } else if (message.type === 'event') {
        if (message.event === 'output' && message.body?.category === 'stderr') process.stderr.write(message.body.output);
        const target = events.get(message.event);
        if (target) { events.delete(message.event); target.resolve(message.body); }
        else queued.push(message);
      }
    }
  });
  function request(command, args) {
    const seq = sequence++;
    const result = new Promise((resolve, reject) => requests.set(seq, {resolve, reject}));
    const body = Buffer.from(JSON.stringify({seq, type:'request', command, arguments:args}));
    child.stdin.write('Content-Length: ' + body.length + '\r\n\r\n'); child.stdin.write(body);
    return result;
  }
  function event(name) {
    const index = queued.findIndex(message => message.event === name);
    if (index >= 0) return Promise.resolve(queued.splice(index, 1)[0].body);
    return new Promise((resolve, reject) => events.set(name, {resolve, reject}));
  }
  try {
    const capabilities = await request('initialize', {adapterID:'veyra',pathFormat:'path',linesStartAt1:true,columnsStartAt1:true});
    assert.equal(capabilities.supportsConfigurationDoneRequest, true);
    const launch = request('launch', {program});
    // Some adapters delay the launch response until configurationDone. Surface
    // launch errors immediately even if initialized is never delivered.
    await Promise.race([event('initialized'), launch.then(() => new Promise(() => {}))]);
    const result = await request('setBreakpoints', {source:{path:source},breakpoints:[{line:Number(line)}]});
    assert.equal(result.breakpoints.length, 1);
    await Promise.all([launch, request('configurationDone', {})]);
    const stopped = await event('stopped');
    assert.equal(stopped.reason, 'breakpoint');
    const stack = await request('stackTrace', {threadId:stopped.threadId});
    const frame = stack.stackFrames[0];
    assert.equal(frame.source.path, source);
    assert.equal(frame.line, Number(line));
    const scopes = await request('scopes', {frameId:frame.id});
    const variables = [];
    for (const scope of scopes.scopes.filter(scope => !scope.expensive)) {
      const result = await request('variables', {variablesReference:scope.variablesReference});
      variables.push(...result.variables);
    }
    const variable = variables.find(value => value.name === expectedName);
    assert.equal(variable?.value, expectedValue);
    await request('continue', {threadId:stopped.threadId});
    await event('terminated');
    console.log(JSON.stringify({backend, program, source, line:frame.line, variable:variable.name, value:variable.value}));
  } finally {
    clearTimeout(deadline);
    child.stdin.end(); child.kill();
  }
}
run(process.argv.slice(2)).catch(error => {console.error(error); process.exitCode = 1;});
