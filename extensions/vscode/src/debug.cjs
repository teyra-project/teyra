'use strict';
const path = require('node:path');
const {executable} = require('./server.cjs');

async function nativeAdapter({backend = 'lldb', configured, trusted, platform = process.platform, searchPath = process.env.PATH || ''}) {
  if (!trusted) throw new Error('Debugging Veyra programs requires a trusted workspace.');
  if (backend !== 'lldb' && backend !== 'gdb') throw new Error('Veyra debugger must be lldb or gdb.');
  const name = backend === 'lldb' ? 'lldb-dap' : 'gdb';
  const args = backend === 'lldb' ? [] : ['--nx', '--quiet', '--interpreter=dap'];
  if (configured) {
    if (!path.isAbsolute(configured) || !await executable(configured)) {
      throw new Error('The configured Veyra debug adapter must be an absolute executable path.');
    }
    return {command: configured, args};
  }
  for (const directory of searchPath.split(path.delimiter)) {
    if (!path.isAbsolute(directory)) continue;
    const command = path.join(directory, name + (platform === 'win32' ? '.exe' : ''));
    if (await executable(command)) return {command, args};
  }
  if (platform === 'darwin' && backend === 'lldb' && await executable('/usr/bin/xcrun')) {
    return {command: '/usr/bin/xcrun', args: ['lldb-dap']};
  }
  throw new Error('Install ' + name + ' or set the absolute adapter executable in your Veyra debug configuration.');
}

async function nativeAdapterWithViews(options) {
  const native = await nativeAdapter(options);
  return {
    command: process.execPath,
    args: [path.join(__dirname, 'dap-views.cjs'), native.command, ...native.args],
    options: {env: {...process.env, ELECTRON_RUN_AS_NODE: '1'}}
  };
}

function registerDebug(vscode) {
  return vscode.debug.registerDebugAdapterDescriptorFactory('veyra', {
    async createDebugAdapterDescriptor(session) {
      const result = await nativeAdapterWithViews({
        backend: session.configuration.backend,
        configured: session.configuration.adapterPath,
        trusted: vscode.workspace.isTrusted
      });
      return new vscode.DebugAdapterExecutable(result.command, result.args, result.options);
    }
  });
}
module.exports = {nativeAdapter, nativeAdapterWithViews, registerDebug};
