'use strict';
const vscode = require('vscode');
const {LanguageClient, TransportKind, State} = require('vscode-languageclient/node');
const {resolveServer} = require('./server.cjs');
const {createWatchers, disposeWatchers} = require('./watchers.cjs');
const {registerDebug} = require('./debug.cjs');
const {openTrace} = require('./reactivity-trace.cjs');
let client;
let output;
let status;
let lifecycle = Promise.resolve();
const labels = {auto: 'Auto', macos: 'macOS', windows: 'Windows', linux: 'Linux', ios: 'iOS', android: 'Android'};
function options() {
  const configuration = vscode.workspace.getConfiguration('teyra');
  const target = configuration.get('target', 'auto');
  return {projectRoot: configuration.get('projectRoot', ''), target: target === 'host' ? 'auto' : target, diagnostics: configuration.get('diagnostics', true), debounceMs: configuration.get('debounceMs', 90)};
}
function configuredExecutable() {
  const configuration = vscode.workspace.getConfiguration('teyra');
  if (vscode.workspace.isTrusted) return configuration.get('serverPath', '');
  return configuration.inspect('serverPath')?.globalValue || '';
}
function updateStatus() {
  const target = options().target;
  status.text = `Teyra · ${labels[target] || target}`;
  status.tooltip = 'Choose automatic target detection or a fixed platform for Teyra';
  if (vscode.window.activeTextEditor?.document.languageId === 'teyra') status.show();
  else status.hide();
}
async function start(context) {
  if (client) { const previous = client; client = undefined; await previous.stop(); }
  const command = await resolveServer({extensionPath: context.extensionPath, configured: configuredExecutable()});
  output.appendLine(`Starting native Teyra language server: ${command}`);
  const watchers = createWatchers(vscode.workspace, vscode.RelativePattern);
  // Workspace settings cannot authorize a syntax artifact. Restricted mode
  // also strips the inherited opt-in from the editor's environment.
  const env = {...process.env};
  if (!vscode.workspace.isTrusted) env.TEYRA_SYNTAX_PLUGIN = '';
  const next = new LanguageClient('teyra', 'Teyra', {command, transport: TransportKind.stdio, options: {env}}, {
    documentSelector: [{scheme: 'file', language: 'teyra'}],
    initializationOptions: options(),
    synchronize: {configurationSection: 'teyra', fileEvents: watchers},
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
    void vscode.window.showErrorMessage(`Teyra: ${error.message || error}`, 'Open Settings', 'Show Output').then(action => {
      if (action === 'Open Settings') void vscode.commands.executeCommand('workbench.action.openSettings', 'teyra.serverPath');
      if (action === 'Show Output') output.show();
    });
    throw error;
  });
}
async function activate(context) {
  output = vscode.window.createOutputChannel('Teyra', {log: true});
  status = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Right, 50);
  status.command = 'teyra.selectTarget';
  context.subscriptions.push(output, status, registerDebug(vscode),
    vscode.commands.registerCommand('teyra.restartServer', () => enqueueStart(context)),
    vscode.commands.registerCommand('teyra.showOutput', () => output.show()),
    vscode.commands.registerCommand('teyra.openReactivityTrace', uri => openTrace(vscode, uri)),
    vscode.commands.registerCommand('teyra.selectTarget', async () => {
      const current = options().target;
      const choices = Object.entries(labels).map(([value, label]) => ({label, description: value === current ? 'Current target' : undefined, value}));
      const selected = await vscode.window.showQuickPick(choices, {title: 'Teyra target platform', placeHolder: 'Detect each document’s platform or choose a fixed target'});
      if (selected) await vscode.workspace.getConfiguration('teyra').update('target', selected.value, vscode.workspace.workspaceFolders?.length ? vscode.ConfigurationTarget.Workspace : vscode.ConfigurationTarget.Global);
    }),
    ...['teyra-stdlib', 'teyra-sdk'].map(scheme => vscode.workspace.registerTextDocumentContentProvider(scheme, {
      async provideTextDocumentContent(uri, token) {
        if (!client) throw new Error('Teyra language server is not running.');
        const contents = await client.sendRequest('teyra/virtualDocument', {uri: uri.toString()}, token);
        return contents;
      }
    })),
    vscode.window.onDidChangeActiveTextEditor(updateStatus),
    vscode.workspace.onDidChangeConfiguration(event => {
      if (event.affectsConfiguration('teyra.target')) updateStatus();
      if (event.affectsConfiguration('teyra.serverPath')) void enqueueStart(context).catch(() => {});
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
