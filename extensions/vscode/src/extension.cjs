'use strict';
const vscode = require('vscode');
const {LanguageClient, TransportKind, State} = require('vscode-languageclient/node');
const {resolveServer} = require('./server.cjs');
const {createWatchers, disposeWatchers} = require('./watchers.cjs');
const {registerDebug} = require('./debug.cjs');
let client;
let output;
let status;
let lifecycle = Promise.resolve();
const labels = {host: 'Host', macos: 'macOS', windows: 'Windows', linux: 'Linux', ios: 'iOS', android: 'Android'};
function options() {
  const configuration = vscode.workspace.getConfiguration('veyra');
  return {projectRoot: configuration.get('projectRoot', ''), target: configuration.get('target', 'host'), diagnostics: configuration.get('diagnostics', true), debounceMs: configuration.get('debounceMs', 350)};
}
function configuredExecutable() {
  const configuration = vscode.workspace.getConfiguration('veyra');
  if (vscode.workspace.isTrusted) return configuration.get('serverPath', '');
  return configuration.inspect('serverPath')?.globalValue || '';
}
function updateStatus() {
  const target = options().target;
  status.text = `Veyra · ${labels[target] || target}`;
  status.tooltip = 'Select the target OS used for Veyra diagnostics and platform-specific imports';
  if (vscode.window.activeTextEditor?.document.languageId === 'veyra') status.show();
  else status.hide();
}
async function start(context) {
  if (client) { const previous = client; client = undefined; await previous.stop(); }
  const command = await resolveServer({extensionPath: context.extensionPath, configured: configuredExecutable()});
  output.appendLine(`Starting native Veyra language server: ${command}`);
  const watchers = createWatchers(vscode.workspace, vscode.RelativePattern);
  const next = new LanguageClient('veyra', 'Veyra', {command, transport: TransportKind.stdio}, {
    documentSelector: [{scheme: 'file', language: 'veyra'}],
    initializationOptions: options(),
    synchronize: {configurationSection: 'veyra', fileEvents: watchers},
    outputChannel: output,
    markdown: {isTrusted: false, supportHtml: false}
  });
  client = next;
  try { await next.start(); }
  catch (error) { disposeWatchers(watchers); if (client === next) client = undefined; throw error; }
  // A stopped/restarted client owns no outstanding file watcher.
  next.onDidChangeState(event => { if (event.newState === State.Stopped) disposeWatchers(watchers); });
}
function enqueueStart(context) {
  lifecycle = lifecycle.catch(() => {}).then(() => start(context));
  return lifecycle.catch(error => {
    output.appendLine(String(error?.stack || error));
    void vscode.window.showErrorMessage(`Veyra: ${error.message || error}`, 'Open Settings', 'Show Output').then(action => {
      if (action === 'Open Settings') void vscode.commands.executeCommand('workbench.action.openSettings', 'veyra.serverPath');
      if (action === 'Show Output') output.show();
    });
    throw error;
  });
}
async function activate(context) {
  output = vscode.window.createOutputChannel('Veyra', {log: true});
  status = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Right, 50);
  status.command = 'veyra.selectTarget';
  context.subscriptions.push(output, status, registerDebug(vscode),
    vscode.commands.registerCommand('veyra.restartServer', () => enqueueStart(context)),
    vscode.commands.registerCommand('veyra.showOutput', () => output.show()),
    vscode.commands.registerCommand('veyra.selectTarget', async () => {
      const current = options().target;
      const choices = Object.entries(labels).map(([value, label]) => ({label, description: value === current ? 'Current target' : undefined, value}));
      const selected = await vscode.window.showQuickPick(choices, {title: 'Veyra target platform', placeHolder: 'Choose the OS for module resolution and diagnostics'});
      if (selected) await vscode.workspace.getConfiguration('veyra').update('target', selected.value, vscode.workspace.workspaceFolders?.length ? vscode.ConfigurationTarget.Workspace : vscode.ConfigurationTarget.Global);
    }),
    ...['veyra-stdlib', 'veyra-sdk'].map(scheme => vscode.workspace.registerTextDocumentContentProvider(scheme, {
      async provideTextDocumentContent(uri, token) {
        if (!client) throw new Error('Veyra language server is not running.');
        const contents = await client.sendRequest('veyra/virtualDocument', {uri: uri.toString()}, token);
        return contents;
      }
    })),
    vscode.window.onDidChangeActiveTextEditor(updateStatus),
    vscode.workspace.onDidChangeConfiguration(event => {
      if (event.affectsConfiguration('veyra.target')) updateStatus();
      if (event.affectsConfiguration('veyra.serverPath')) void enqueueStart(context).catch(() => {});
    }),
    vscode.workspace.onDidGrantWorkspaceTrust(() => { void enqueueStart(context).catch(() => {}); })
  );
  updateStatus();
  await enqueueStart(context).catch(() => {});
  return {getClient: () => client};
}
async function deactivate() {
  await lifecycle.catch(() => {});
  const previous = client; client = undefined;
  if (previous) await previous.stop();
}
module.exports = {activate, deactivate};
