'use strict';
const fs = require('node:fs/promises');
const fsNative = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {createHash} = require('node:crypto');
const {runTests} = require('@vscode/test-electron');
const {canonicalCodeExecutable} = require('./electronPreflight.cjs');

async function fileSha256(file) {
  const hash = createHash('sha256');
  for await (const chunk of fsNative.createReadStream(file)) hash.update(chunk);
  return hash.digest('hex');
}

async function main() {
  const extensionRoot = path.resolve(__dirname, '..');
  const taskRoot = path.resolve(extensionRoot, '..', '..');
  const logs = path.join(taskRoot, 'logs');
  const server = process.env.VEYRA_LSP_SERVER || '';
  const vscodeExecutable = canonicalCodeExecutable(process.env.VSCODE_TEST_EXECUTABLE || '');
  if (!path.isAbsolute(server) || !path.isAbsolute(vscodeExecutable)) {
    throw new Error('VEYRA_LSP_SERVER and VSCODE_TEST_EXECUTABLE must be explicit absolute paths.');
  }
  await fs.access(server, fsNative.constants.X_OK);
  await fs.access(vscodeExecutable, fsNative.constants.X_OK);
  const clientPackage = JSON.parse(await fs.readFile(path.join(extensionRoot, 'node_modules', 'vscode-languageclient', 'package.json'), 'utf8'));
  if (clientPackage.version !== '11.0.0') throw new Error(`Expected local vscode-languageclient 11.0.0, found ${clientPackage.version}.`);
  await fs.mkdir(logs, {recursive:true});
  const artifacts = await fs.mkdtemp(path.join(logs, 'ontype-vscode-host-'));
  // Keep Electron's Unix socket paths short. Preserve the workspace and all
  // logs/report metadata outside the short-lived OS-owned profile directories.
  const isolation = await fs.mkdtemp(path.join(os.tmpdir(), 'vsc-'));
  const workspace = path.join(isolation, 'workspace');
  const profile = path.join(isolation, 'profile');
  const extensions = path.join(isolation, 'extensions');
  if (profile.length > 48) throw new Error('The isolated VS Code profile path is too long for macOS IPC sockets.');
  const reportPath = path.join(artifacts, 'report.json');
  const stdoutPath = path.join(artifacts, 'stdout.log');
  const stderrPath = path.join(artifacts, 'stderr.log');
  const metadataPath = path.join(artifacts, 'run.json');
  await fs.mkdir(workspace, {recursive:true});
  await fs.mkdir(profile, {recursive:true});
  await fs.mkdir(extensions, {recursive:true});
  const profileUser = path.join(profile, 'User');
  const profileSettings = path.join(profileUser, 'settings.json');
  await fs.mkdir(profileUser, {recursive:true});
  await fs.writeFile(profileSettings, JSON.stringify({'veyra.serverPath':server}, null, 2) + '\n');
  await fs.writeFile(path.join(workspace, 'main.ve'), 'fn main():int=>0;\n');
  const stdout = fsNative.createWriteStream(stdoutPath);
  const stderr = fsNative.createWriteStream(stderrPath);
  const changedEnvironment = ['PATH','VSCODE_IPC_HOOK_CLI','VSCODE_PID','ELECTRON_RUN_AS_NODE'];
  const previousEnvironment = new Map(changedEnvironment.map(key => [key, process.env[key]]));
  process.env.PATH = `${path.dirname(server)}${path.delimiter}${process.env.PATH || ''}`;
  for (const key of changedEnvironment.slice(1)) delete process.env[key];
  let exitCode = null;
  let runError = null;
  let shutdownRequested = false;
  let timedOut = false;
  let timeoutEscalation = null;
  const requestShutdown = () => {
    if (shutdownRequested) return;
    shutdownRequested = true;
    process.stderr.write('Requesting graceful shutdown of isolated VS Code test process.\n');
    process.kill(process.pid, 'SIGINT');
    timeoutEscalation = setTimeout(() => {
      process.stderr.write('Escalating shutdown of the isolated VS Code test process.\n');
      process.kill(process.pid, 'SIGINT');
    }, 15000);
    timeoutEscalation.unref();
  };
  const timeout = setTimeout(() => {
    timedOut = true;
    process.stderr.write('VS Code test-electron exceeded the 10 minute limit.\n');
    requestShutdown();
  }, 600000);
  const reportMonitor = setInterval(async () => {
    try {
      const report = JSON.parse(await fs.readFile(reportPath, 'utf8'));
      if (report.passed === false) requestShutdown();
    } catch { /* The host report is written only after the assertions finish. */ }
  }, 250);
  try {
    exitCode = await runTests({
      vscodeExecutablePath: vscodeExecutable,
      extensionDevelopmentPath: extensionRoot,
      extensionTestsPath: path.join(extensionRoot, 'test', 'integration.cjs'),
      launchArgs: [workspace, '--disable-extensions', `--user-data-dir=${profile}`, `--extensions-dir=${extensions}`],
      extensionTestsEnv: {
        VEYRA_LSP_SERVER: server,
        VEYRA_VSCODE_TEST_ROOT: workspace,
        VEYRA_VSCODE_TEST_REPORT: reportPath
      },
      reuseMachineInstall: false,
      stdout,
      stderr
    });
  } catch (error) {
    runError = String(error?.stack || error);
  } finally {
    clearTimeout(timeout);
    clearInterval(reportMonitor);
    if (timeoutEscalation) clearTimeout(timeoutEscalation);
    for (const [key,value] of previousEnvironment) {
      if (value === undefined) delete process.env[key];
      else process.env[key] = value;
    }
    await Promise.all([
      new Promise((resolve, reject) => stdout.end(error => error ? reject(error) : resolve())),
      new Promise((resolve, reject) => stderr.end(error => error ? reject(error) : resolve()))
    ]);
  }
  let report = null;
  let reportError = null;
  try { report = JSON.parse(await fs.readFile(reportPath, 'utf8')); }
  catch (error) { reportError = String(error); }
  const metadata = {
    launchMechanism: '@vscode/test-electron.runTests',
    vscodeExecutable,
    vscodeExecutableSha256: await fileSha256(vscodeExecutable),
    extensionDevelopmentPath: extensionRoot,
    extensionTestsPath: path.join(extensionRoot, 'test', 'integration.cjs'),
    server,
    serverSha256: await fileSha256(server),
    workspace,
    profile,
    extensions,
    profileSettings,
    profileSettingsSha256: await fileSha256(profileSettings),
    isolation,
    reportPath,
    stdoutPath,
    stderrPath,
    exitCode,
    runError,
    reportError,
    timedOut,
    timeoutMs: 600000,
    report
  };
  await fs.writeFile(metadataPath, JSON.stringify(metadata, null, 2) + '\n');
  process.stdout.write(`VS Code test-electron artifacts retained at ${artifacts}\n`);
  if (runError) throw new Error(`VS Code test-electron failed: ${runError}`);
  if (timedOut) throw new Error('VS Code test-electron timed out.');
  if (exitCode !== 0) throw new Error(`VS Code test-electron exited with ${exitCode}.`);
  if (!report?.passed || !Array.isArray(report.tests)) throw new Error(`VS Code host test failed: ${reportError || reportPath}`);
  process.stdout.write(`Passed ${report.tests.length} VS Code host checks.\n`);
}

main().catch(error => { process.stderr.write(`${error.stack || error}\n`); process.exitCode = 1; });
