'use strict';

const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');

const limit = 16 * 1024 * 1024;
const kinds = new Set(['event', 'reaction', 'effect', 'store', 'computed', 'view']);
const isId = value => typeof value === 'string' && /^[1-9]\d{0,19}$/.test(value) && BigInt(value) <= 0xffffffffffffffffn;
const isCount = value => Number.isSafeInteger(value) && value >= 0;

function parseTrace(bytes) {
  if (Buffer.byteLength(bytes) > limit) throw new Error('Trace exceeds 16 MiB.');
  let data;
  try {
    data = JSON.parse(typeof bytes === 'string' ? bytes : new TextDecoder('utf-8', {fatal: true}).decode(bytes));
  } catch {
    throw new Error('Expected UTF-8 JSON from traceJson().');
  }
  if (data?.version !== 1 || !isCount(data.dropped) ||
      !Array.isArray(data.records) || data.records.length > 65536) {
    throw new Error('Expected a version 1 Teyra reactivity trace.');
  }
  let previous = 0n;
  let time = 0;
  // Rebuild each row, dropping any fields outside the inspector's public schema.
  const records = data.records.map((row, index) => {
    if (!isId(row?.id) || BigInt(row.id) <= previous || !isId(row.unit) ||
        !(row.parent === '0' || (isId(row.parent) && BigInt(row.parent) < BigInt(row.id))) ||
        !isCount(row.timeNanos) || row.timeNanos < time || !kinds.has(row.kind) ||
        typeof row.name !== 'string' || !Array.isArray(row.sources) || !row.sources.every(isId)) {
      throw new Error('Invalid reactivity record #' + (index + 1) + '.');
    }
    previous = BigInt(row.id);
    time = row.timeNanos;
    const {id, unit, parent, kind, timeNanos, name, sources} = row;
    return {id, unit, parent, kind, timeNanos, name, sources};
  });
  return {version: 1, dropped: data.dropped, records};
}

function renderTrace(bytes) {
  const trace = parseTrace(bytes);
  const content = JSON.stringify(trace).replace(/[<>&\u2028\u2029]/g,
    ch => '\\u' + ch.charCodeAt(0).toString(16).padStart(4, '0'));
  const nonce = crypto.randomBytes(24).toString('base64');
  return fs.readFileSync(path.join(__dirname, 'reactivity-trace.html'), 'utf8')
    .replaceAll('__NONCE__', nonce).replace('__TRACE__', () => content);
}

async function openTrace(vscode, resource) {
  try {
    if (!resource || resource.scheme !== 'file' || !resource.path?.endsWith('.teyra-trace.json')) {
      const chosen = await vscode.window.showOpenDialog({
        title: 'Open Teyra Reactivity Trace', canSelectMany: false, filters: {'Reactivity trace': ['json']}
      });
      if (!chosen?.length) return;
      resource = chosen[0];
    }
    const stat = await vscode.workspace.fs.stat(resource);
    if (stat.size > limit) throw new Error('Trace exceeds 16 MiB.');
    if (!(stat.type & vscode.FileType.File)) throw new Error('Select a JSON trace file.');
    const html = renderTrace(await vscode.workspace.fs.readFile(resource));
    const panel = vscode.window.createWebviewPanel('teyra.reactivityTrace',
      'Teyra · ' + path.basename(resource.path), vscode.ViewColumn.Active,
      {enableScripts: true, enableCommandUris: false, localResourceRoots: []});
    panel.webview.html = html;
  } catch (error) {
    void vscode.window.showErrorMessage('Teyra: ' + (error.message || String(error)));
  }
}

module.exports = {openTrace, parseTrace, renderTrace};
