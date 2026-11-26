'use strict';
// Small host fixture for the on-type provider. It intentionally avoids
// imports/platform modules so those providers cannot gate formatting checks.
const vscode = require('vscode');
const fs = require('node:fs/promises');
const path = require('node:path');
const assert = require('node:assert/strict');
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));

async function until(action, predicate, description, timeout = 30000) {
  const deadline = Date.now() + timeout;
  let last;
  while (Date.now() < deadline) {
    last = await action();
    if (predicate(last)) return last;
    await delay(100);
  }
  throw new Error(`Timeout: ${description}; last=${JSON.stringify(last)}`);
}

async function replace(document, contents) {
  const edit = new vscode.WorkspaceEdit();
  edit.replace(document.uri, new vscode.Range(document.positionAt(0), document.positionAt(document.getText().length)), contents);
  assert.equal(await vscode.workspace.applyEdit(edit), true);
}

function applyEdits(text, document, edits) {
  const position = (range, side) => {
    const point = range[side];
    if (Number.isInteger(point?.line) && Number.isInteger(point?.character)) {
      return new vscode.Position(point.line, point.character);
    }
    if (Number.isInteger(point?.lineNumber) && Number.isInteger(point?.column)) {
      return new vscode.Position(point.lineNumber - 1, point.column - 1);
    }
    const prefix = side === 'start' ? 'start' : 'end';
    return new vscode.Position(range[`${prefix}LineNumber`] - 1, range[`${prefix}Column`] - 1);
  };
  const ordered = edits.map(edit => ({
    start: document.offsetAt(position(edit.range, 'start')),
    end: document.offsetAt(position(edit.range, 'end')),
    text: edit.newText ?? edit.text
  })).sort((left, right) => right.start - left.start);
  for (const edit of ordered) text = text.slice(0, edit.start) + edit.text + text.slice(edit.end);
  return text;
}

exports.run = async function () {
  const passed = [];
  try {
    const root = process.env.TEYRA_VSCODE_TEST_ROOT;
    assert.ok(root, 'isolated fixture root is provided');
    const extension = vscode.extensions.getExtension('teyra-local.teyra-language');
    assert.ok(extension, 'development extension is registered');
    const api = await extension.activate();
    const client = api.getClient();
    assert.ok(client, 'native language client started');

    const uri = vscode.Uri.file(path.join(root, 'main.te'));
    const document = await vscode.workspace.openTextDocument(uri);
    await vscode.window.showTextDocument(document);
    assert.equal(document.languageId, 'teyra');
    const onTypeFeature = client.getFeature('textDocument/onTypeFormatting');
    assert.ok(onTypeFeature, 'language client exposes its on-type feature');
    const featureState = onTypeFeature.getState();
    const registrations = Array.from(onTypeFeature._registrations?.values?.() || [], value => value.data.registerOptions);
    passed.push(`on-type negotiation state=${JSON.stringify(featureState)} options=${JSON.stringify(registrations)}`);
    assert.equal(featureState.registrations, true, 'server capability registered an on-type provider');
    assert.equal(featureState.matches, true, 'registered provider matches the open .te document');
    assert.ok(onTypeFeature.getProvider(document), 'language client has a provider for the open document');
    const options = {tabSize: 2, insertSpaces: true};
    const source = '// UTF-16 prefix 😀\nfn main(){return 1;}';
    await replace(document, source);

    const rawEdits = await client.sendRequest('textDocument/onTypeFormatting', {
      textDocument: {uri: uri.toString()}, position: {line: 1, character: document.lineAt(1).text.indexOf('}')},
      ch: ';', options
    });
    passed.push(`raw on-type response=${JSON.stringify(rawEdits)}`);
    assert.equal(rawEdits?.length, 1, 'the connected server returns a formatting edit for the same request');

    const semicolon = await until(
      () => vscode.commands.executeCommand('_executeFormatOnTypeProvider', uri,
        new vscode.Position(1, document.lineAt(1).text.indexOf('}')), ';', options),
      edits => Array.isArray(edits) && edits.length > 0,
      'registered semicolon formatting provider'
    );
    assert.ok(semicolon.length > 0);
    assert.equal(semicolon[0].range.startLineNumber ?? semicolon[0].range.start.line + 1, 2);
    assert.equal(applyEdits(source, document, semicolon), applyEdits(source, document, rawEdits));
    assert.equal(document.getText(), source, 'provider returns an edit without changing the unsaved buffer');
    passed.push('VS Code invokes semicolon on-type formatting and preserves the unsaved buffer');

    const closeSource = 'fn main(){return 1;}';
    await replace(document, closeSource);
    const closePosition = new vscode.Position(0, document.lineAt(0).text.length);
    const rawClose = await client.sendRequest('textDocument/onTypeFormatting', {
      textDocument: {uri: uri.toString()}, position: {line: closePosition.line, character: closePosition.character},
      ch: '}', options: {tabSize: 4, insertSpaces: false}
    });
    assert.ok(rawClose?.length > 0, 'the server returns a closing-brace edit');
    const close = await until(
      () => vscode.commands.executeCommand('_executeFormatOnTypeProvider', uri,
        closePosition, '}', {tabSize: 4, insertSpaces: false}),
      edits => Array.isArray(edits) && edits.length > 0,
      'registered closing-brace formatting provider'
    );
    assert.ok(close.length > 0);
    assert.equal(close[0].range.startLineNumber ?? close[0].range.start.line + 1, 1);
    assert.equal(applyEdits(closeSource, document, close), applyEdits(closeSource, document, rawClose));
    passed.push('VS Code invokes closing-brace formatting with tabs');

    const enterSource = 'fn main() {\r\nreturn 1;\r\n}\r\n';
    await replace(document, enterSource);
    const enterBuffer = document.getText();
    const enterPosition = new vscode.Position(1, 0);
    const enterOptions = {tabSize: 3, insertSpaces: false};
    const rawEnter = await client.sendRequest('textDocument/onTypeFormatting', {
      textDocument: {uri: uri.toString()}, position: {line: enterPosition.line, character: enterPosition.character},
      ch: '\n', options: enterOptions
    });
    assert.ok(rawEnter?.length > 0, 'the server returns a newline-formatting edit');
    const enter = await until(
      () => vscode.commands.executeCommand('_executeFormatOnTypeProvider', uri,
        enterPosition, '\n', enterOptions),
      edits => Array.isArray(edits) && edits.length > 0,
      'registered newline on-type formatting provider'
    );
    assert.ok(enter.length > 0);
    const enterStartLine = enter[0].range.startLineNumber ?? enter[0].range.start.line + 1;
    const enterEndLine = enter[0].range.endLineNumber ?? enter[0].range.end.line + 1;
    assert.ok(enterStartLine >= 2 && enterEndLine <= 3);
    assert.equal(applyEdits(enterBuffer, document, enter), applyEdits(enterBuffer, document, rawEnter));
    assert.equal(document.getText(), enterBuffer, 'newline formatting leaves editor application to VS Code');
    passed.push('VS Code invokes newline formatting with the document EOL and editor options');

    const cancelled = new vscode.CancellationTokenSource();
    cancelled.cancel();
    await assert.rejects(client.sendRequest('textDocument/onTypeFormatting', {
      textDocument: {uri: uri.toString()}, position: {line: enterPosition.line, character: enterPosition.character}, ch: '\n',
      options: {tabSize: 4, insertSpaces: true}
    }, cancelled.token), error => /cancel/i.test(String(error?.message || error)));
    cancelled.dispose();
    passed.push('pre-cancelled on-type requests do not return edits');

    await vscode.commands.executeCommand('workbench.action.files.revert');
    await vscode.commands.executeCommand('workbench.action.closeAllEditors');
    await client.stop();
    await fs.writeFile(process.env.TEYRA_VSCODE_TEST_REPORT, JSON.stringify({passed: true, tests: passed}, null, 2) + '\n');
  } catch (error) {
    const reportPath = process.env.TEYRA_VSCODE_TEST_REPORT;
    if (reportPath) {
      await fs.writeFile(reportPath, JSON.stringify({passed: false, tests: passed, error: String(error?.stack || error)}, null, 2) + '\n').catch(() => {});
    }
    console.error(error?.stack || error);
    throw error;
  }
};
