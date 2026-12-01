'use strict';
const fs = require('node:fs/promises');
const fsNative = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {spawn} = require('node:child_process');
const {createHash} = require('node:crypto');
const {once} = require('node:events');

const timeoutMs = 600000;

async function executable(name) {
  const file = process.env[name] || '';
  if (!path.isAbsolute(file)) throw new Error(`${name} must be an absolute path to an executable.`);
  const resolved = await fs.realpath(file);
  if (!(await fs.stat(resolved)).isFile()) throw new Error(`${name} is not a regular file: ${resolved}`);
  await fs.access(resolved, fsNative.constants.X_OK);
  return resolved;
}

async function fileSha256(file) {
  const hash = createHash('sha256');
  for await (const chunk of fsNative.createReadStream(file)) hash.update(chunk);
  return hash.digest('hex');
}

async function launch(executablePath, args, env, stdoutPath, stderrPath) {
  const stdout = await fs.open(stdoutPath, 'w');
  try {
    const stderr = await fs.open(stderrPath, 'w');
    try {
      const host = spawn(executablePath, args, {env, stdio: ['ignore', stdout.fd, stderr.fd]});
      let timedOut = false;
      let forceStop;
      const stop = () => {
        if (forceStop) return;
        host.kill('SIGTERM');
        forceStop = setTimeout(() => host.kill('SIGKILL'), 5000);
      };
      const timeout = setTimeout(() => { timedOut = true; stop(); }, timeoutMs);
      process.once('SIGINT', stop);
      process.once('SIGTERM', stop);
      try {
        const [exitCode, signal] = await once(host, 'close');
        return {exitCode, signal, timedOut};
      } finally {
        clearTimeout(timeout);
        clearTimeout(forceStop);
        process.removeListener('SIGINT', stop);
        process.removeListener('SIGTERM', stop);
      }
    } finally {
      await stderr.close();
    }
  } finally {
    await stdout.close();
  }
}

async function main() {
  const extensionRoot = path.resolve(__dirname, '..');
  const logs = path.resolve(extensionRoot, '..', '..', 'logs');
  const server = await executable('TEYRA_LSP_SERVER');
  const vscodeExecutable = await executable('VSCODE_TEST_EXECUTABLE');
  const extensionTestsPath = path.join(__dirname, 'integration.cjs');
  await fs.mkdir(logs, {recursive: true});
  const artifacts = await fs.mkdtemp(path.join(logs, 'vscode-host-'));
  // The default macOS TMPDIR can be longer than Electron allows for sockets.
  const tempRoot = process.platform === 'darwin' ? '/tmp' : os.tmpdir();
  const isolation = await fs.realpath(await fs.mkdtemp(path.join(tempRoot, 'vsc-')));
  const workspace = path.join(isolation, 'workspace');
  const profile = path.join(isolation, 'profile');
  const extensions = path.join(isolation, 'extensions');
  const profileUser = path.join(profile, 'User');
  const profileSettings = path.join(profileUser, 'settings.json');
  const reportPath = path.join(artifacts, 'report.json');
  const stdoutPath = path.join(artifacts, 'stdout.log');
  const stderrPath = path.join(artifacts, 'stderr.log');
  await fs.mkdir(workspace, {recursive: true});
  await fs.mkdir(profileUser, {recursive: true});
  await fs.mkdir(extensions, {recursive: true});
  await fs.writeFile(profileSettings, JSON.stringify({
    'teyra.serverPath': server,
    'security.workspace.trust.enabled': false,
    'workbench.startupEditor': 'none',
    'update.mode': 'none',
    'telemetry.telemetryLevel': 'off'
  }, null, 2) + '\n');
  await fs.writeFile(path.join(workspace, 'main.te'), 'import {value} from "./value";\nfn main():int{const saved=value();return saved;}\n');
  await fs.writeFile(path.join(workspace, 'value.macos.te'), 'export fn value():int=>7;\n');
  await fs.writeFile(path.join(workspace, 'value.windows.te'), 'export fn value():int=>9;\n');

  const env = {
    ...process.env,
    PATH: `${path.dirname(server)}${path.delimiter}${process.env.PATH || ''}`,
    TEYRA_LSP_SERVER: server,
    TEYRA_VSCODE_TEST_ROOT: workspace,
    TEYRA_VSCODE_TEST_REPORT: reportPath
  };
  for (const name of ['VSCODE_IPC_HOOK_CLI', 'VSCODE_PID', 'ELECTRON_RUN_AS_NODE']) delete env[name];
  const args = [workspace, '--disable-extensions', '--disable-updates', '--skip-welcome', '--skip-release-notes',
    `--user-data-dir=${profile}`, `--extensions-dir=${extensions}`,
    `--extensionDevelopmentPath=${extensionRoot}`, `--extensionTestsPath=${extensionTestsPath}`];
  process.stdout.write(`VS Code host test artifacts: ${artifacts}\n`);
  const {exitCode, signal, timedOut} = await launch(vscodeExecutable, args, env, stdoutPath, stderrPath);
  const report = await fs.readFile(reportPath, 'utf8').then(JSON.parse).catch(() => null);
  const metadata = {
    vscodeExecutable,
    vscodeExecutableSha256: await fileSha256(vscodeExecutable),
    extensionDevelopmentPath: extensionRoot,
    extensionTestsPath,
    server,
    serverSha256: await fileSha256(server),
    workspace, profile, extensions, profileSettings, reportPath, stdoutPath, stderrPath,
    exitCode, signal, timedOut, timeoutMs, report
  };
  await fs.writeFile(path.join(artifacts, 'run.json'), JSON.stringify(metadata, null, 2) + '\n');
  if (timedOut) throw new Error('VS Code host test timed out.');
  if (report?.error) throw new Error(report.error);
  if (exitCode !== 0) throw new Error(`VS Code host exited with ${signal || exitCode}. See ${stderrPath}.`);
  if (!report?.passed || !Array.isArray(report.tests)) throw new Error(`Missing successful VS Code host test report: ${reportPath}`);
  process.stdout.write(`Passed ${report.tests.length} VS Code host checks.\n`);
}

main().catch(error => { process.stderr.write(`${error.stack || error}\n`); process.exitCode = 1; });
