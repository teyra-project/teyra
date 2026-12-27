// Drive the same request sequence an editor uses. A shutdown sent alongside
// initialize can terminate the asynchronous checker before it has replied.
import { spawn } from 'node:child_process';
import { readFile } from 'node:fs/promises';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

export async function* frames(stream) {
  let buffer = Buffer.alloc(0);
  for await (const chunk of stream) {
    buffer = Buffer.concat([buffer, chunk]);
    for (;;) {
      const end = buffer.indexOf('\r\n\r\n');
      if (end === -1) {
        if (buffer.length > 8192) throw new Error('Oversized LSP header');
        break;
      }
      const match = /^Content-Length:[ \t]*(\d+)[ \t]*$/im.exec(buffer.toString('ascii', 0, end));
      if (!match || Number(match[1]) > 8388608) throw new Error('Invalid LSP Content-Length');
      const next = end + 4 + Number(match[1]);
      if (next > buffer.length) break;
      yield JSON.parse(buffer.toString('utf8', end + 4, next));
      buffer = buffer.subarray(next);
    }
  }
  if (buffer.length) throw new Error('Incomplete LSP response');
}

export async function smokeLanguageServer(compiler, cwd) {
  const source = path.join(cwd, 'hello.te');
  const uri = pathToFileURL(source).href;
  const text = await readFile(source, 'utf8');
  const server = spawn(compiler, ['lsp', '--stdio'], { cwd, stdio: ['pipe', 'pipe', 'inherit'] });
  const closed = new Promise(resolve => server.once('close', resolve));
  let error;
  const stop = reason => {
    error ??= reason;
    server.stdin.destroy();
    server.stdout.destroy();
    server.kill();
  };
  server.on('error', stop);
  server.stdin.on('error', stop);
  let phase = 'initialize';
  const timeout = setTimeout(() => stop(new Error('LSP timeout during ' + phase)), 30_000);
  function send(message) {
    const body = JSON.stringify({ jsonrpc: '2.0', ...message });
    server.stdin.write(`Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`);
  }
  try {
    send({ id: 1, method: 'initialize', params: { processId: process.pid, rootUri: pathToFileURL(cwd).href, capabilities: {} } });
    for await (const message of frames(server.stdout)) {
      if (message.method) continue; // diagnostic or progress notification
      if (message.error) throw new Error(`LSP ${phase}: ${message.error.message}`);
      if (phase === 'initialize' && message.id === 1 && message.result?.capabilities?.documentSymbolProvider) {
        send({ method: 'initialized', params: {} });
        send({ method: 'textDocument/didOpen', params: { textDocument: { uri, languageId: 'teyra', version: 1, text } } });
        phase = 'textDocument/documentSymbol';
        send({ id: 2, method: phase, params: { textDocument: { uri } } });
      } else if (phase === 'textDocument/documentSymbol' && message.id === 2 &&
                 Array.isArray(message.result) && message.result.some(symbol => symbol.name === 'main')) {
        send({ method: 'textDocument/didClose', params: { textDocument: { uri } } });
        phase = 'shutdown';
        send({ id: 3, method: phase, params: null });
      } else if (phase === 'shutdown' && message.id === 3 && message.result === null) {
        phase = 'exit';
        send({ method: 'exit' });
        server.stdin.end();
      } else {
        throw new Error('Unexpected language server response during ' + phase);
      }
    }
    const status = await closed;
    if (error) throw error;
    if (phase !== 'exit' || status !== 0) throw new Error(`Language server exited during ${phase} (status ${status})`);
  } finally {
    clearTimeout(timeout);
    server.stdin.destroy();
    if (server.exitCode === null) server.kill();
  }
}
