'use strict';

const {execFileSync} = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const root = path.resolve(__dirname, '..');

function containsLocalPath(bytes) {
  const home = os.homedir();
  const markers = [root, os.tmpdir(), home].filter(value => value.length > 3);
  const binary = bytes.toString('latin1');
  return /\/Users\/[^/\0]+\/|\/(?:private\/)?var\/folders\/|\/home\/(?!linuxbrew\/)[^/\0]+\/|[A-Z]:\\Users\\[^\\\0]+\\/i.test(binary)
    || markers.some(value => bytes.includes(value) || bytes.includes(Buffer.from(value, 'utf16le')));
}

// Work on a copy. The local server and its matching debug symbols remain intact.
function stageServer(source, target, platform) {
  const name = platform.startsWith('win32-') ? 'teyra-lsp.exe' : 'teyra-lsp';
  const binary = path.join(target, name);
  fs.mkdirSync(target, {recursive: true});
  fs.copyFileSync(path.join(source, name), binary);
  if (platform.startsWith('darwin-') && process.platform === 'darwin') {
    execFileSync('/usr/bin/strip', ['-S', binary]);
    execFileSync('/usr/bin/codesign', ['--force', '--sign', '-', binary]);
    execFileSync('/usr/bin/codesign', ['--verify', '--strict', binary]);
  }
  if (containsLocalPath(fs.readFileSync(binary))) {
    throw new Error('Local build path in bundled language server for ' + platform);
  }
  const std = path.join(source, 'std');
  if (fs.existsSync(std)) fs.cpSync(std, path.join(target, 'std'), {recursive: true});
}

function packageExtension(args) {
  const stage = fs.mkdtempSync(path.join(os.tmpdir(), 'teyra-vsix-'));
  try {
    for (const name of ['package.json', 'package-lock.json', 'LICENSE', 'README.md', '.vscodeignore',
      'language-configuration.json', 'snippets', 'syntaxes', 'src', 'node_modules']) {
      fs.cpSync(path.join(root, name), path.join(stage, name), {recursive: true, verbatimSymlinks: true});
    }
    const server = path.join(root, 'server');
    if (fs.existsSync(server)) {
      for (const host of fs.readdirSync(server, {withFileTypes: true})) {
        if (!host.isDirectory() || host.name.startsWith('.')) continue;
        stageServer(path.join(server, host.name), path.join(stage, 'server', host.name), host.name);
      }
    }
    const out = args.findIndex(arg => arg === '--out' || arg === '-o');
    if (out < 0) args.push('--out', root);
    else if (args[out + 1]) args[out + 1] = path.resolve(args[out + 1]);
    const vsce = path.join(root, 'node_modules', '@vscode', 'vsce', 'vsce');
    execFileSync(process.execPath, [vsce, 'package', '--allow-missing-repository', ...args], {
      cwd: stage, stdio: 'inherit'
    });
  } finally {
    fs.rmSync(stage, {recursive: true, force: true});
  }
}

if (require.main === module) packageExtension(process.argv.slice(2));
module.exports = {containsLocalPath};
