'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const {constants} = require('node:fs');
async function executable(candidate) {
  try {
    const stat = await fs.stat(candidate);
    if (!stat.isFile()) return false;
    await fs.access(candidate, process.platform === 'win32' ? constants.F_OK : constants.X_OK);
    return true;
  } catch { return false; }
}
async function resolveServer({extensionPath, configured = '', platform = process.platform, arch = process.arch, searchPath = process.env.PATH || ''}) {
  if (configured) {
    if (!path.isAbsolute(configured)) throw new Error('teyra.serverPath must be an absolute executable path.');
    if (!await executable(configured)) throw new Error(`Teyra language server is not executable: ${configured}`);
    return configured;
  }
  const name = platform === 'win32' ? 'teyra-lsp.exe' : 'teyra-lsp';
  const bundled = path.join(extensionPath, 'server', `${platform}-${arch}`, name);
  if (await executable(bundled)) return bundled;
  for (const directory of searchPath.split(path.delimiter).filter(Boolean)) {
    // Relative PATH entries are not allowed to pick up workspace executables.
    if (!path.isAbsolute(directory)) continue;
    const candidate = path.join(directory, name);
    if (await executable(candidate)) return candidate;
  }
  throw new Error(`No native Teyra language server for ${platform}-${arch}. Build extensions/jsx/lsp.te and set teyra.serverPath, or add teyra-lsp to PATH.`);
}
module.exports = {resolveServer, executable};
