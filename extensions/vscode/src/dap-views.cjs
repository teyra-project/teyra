'use strict';
// DAP middleware that keeps the native LLDB/GDB adapter authoritative and adds
// bounded read-only string/collection summaries for Veyra values. It never
// evaluates source, never writes target memory, and never invents a value when
// the native adapter or target memory cannot answer.
const {spawn} = require('node:child_process');

const maxFrames = 8 * 1024 * 1024;
const maxStringUnits = 4096;
const maxCollectionItems = 16;
const maxElementBytes = 2048;

class Reader {
  constructor(stream, onMessage) {
    this.buffer = Buffer.alloc(0);
    stream.on('data', chunk => {
      this.buffer = Buffer.concat([this.buffer, chunk]);
      while (true) {
        const head = this.buffer.indexOf('\r\n\r\n');
        if (head < 0) return;
        const length = Number(/Content-Length:\s*(\d+)/i.exec(this.buffer.toString('ascii', 0, head))?.[1]);
        if (!Number.isSafeInteger(length) || length < 0 || length > maxFrames) return;
        const end = head + 4 + length;
        if (this.buffer.length < end) return;
        const body = this.buffer.subarray(head + 4, end);
        this.buffer = this.buffer.subarray(end);
        try { onMessage(JSON.parse(body.toString('utf8'))); } catch (_) {}
      }
    });
  }
}
function write(stream, message) {
  const body = Buffer.from(JSON.stringify(message));
  stream.write('Content-Length: ' + body.length + '\r\n\r\n');
  stream.write(body);
}
function hex(value) { return '0x' + value.toString(16); }
function address(value) {
  if (typeof value !== 'string' || !/^0x[0-9a-fA-F]+$/.test(value)) return null;
  try { return BigInt(value); } catch (_) { return null; }
}
function parseType(value) {
  if (typeof value !== 'string') return null;
  let text = value.trim();
  while (text.startsWith('(') && text.endsWith(')')) text = text.slice(1, -1).trim();
  if (text.endsWith('*')) text = text.slice(0, -1).trim();
  while (text.startsWith('(') && text.endsWith(')')) text = text.slice(1, -1).trim();
  return text;
}
function elementType(collection) {
  if (collection.endsWith('[]')) return collection.slice(0, -2);
  if (collection.endsWith('[ ]')) return collection.slice(0, -3);
  return null;
}
function displayString(bytes) {
  if (bytes.length % 2 !== 0) return null;
  let text = '';
  for (let i = 0; i < bytes.length; i += 2) text += String.fromCharCode(bytes.readUInt16LE(i));
  const units = text.length;
  const printable = text.replace(/[\u0000-\u001f\u007f-\u009f]/g, unit => '\\u' + unit.charCodeAt(0).toString(16).padStart(4, '0'));
  return '“' + printable + '” (length=' + units + ')';
}

class Views {
  constructor(child) {
    this.child = child;
    this.nextRequest = 1000000;
    this.nextOut = 1;
    this.pending = new Map();
    this.enrichment = new Map();
    new Reader(child.stdout, message => this.receive(message));
  }
  receive(message) {
    if (message.type === 'response') {
      const request = this.pending.get(message.request_seq);
      if (request) {
        this.pending.delete(message.request_seq);
        if (request.enrichment) {
          const resolve = this.enrichment.get(message.request_seq);
          if (resolve) { this.enrichment.delete(message.request_seq); resolve(message); }
          return;
        } else if (request.forward) {
          const body = message.body;
          if (message.success && request.command === 'variables' && body && Array.isArray(body.variables)) {
            this.enrichVariables(body.variables).then(() => {
              write(process.stdout, {...message, request_seq: request.clientSeq, seq: this.nextSequence()});
            }).catch(() => write(process.stdout, {...message, request_seq: request.clientSeq, seq: this.nextSequence()}));
          } else {
            write(process.stdout, {...message, request_seq: request.clientSeq, seq: this.nextSequence()});
          }
        }
      }
      return;
    }
    write(process.stdout, {...message, seq: this.nextSequence()});
  }
  nextSequence() { const value = this.nextOut; this.nextOut += 1; return value; }
  request(command, args) {
    const seq = this.nextRequest;
    this.nextRequest += 1;
    const promise = new Promise(resolve => this.enrichment.set(seq, resolve));
    this.pending.set(seq, {enrichment:true});
    write(this.child.stdin, {seq, type: 'request', command, arguments: args});
    return promise;
  }
  async readBytes(reference, count) {
    if (count <= 0 || count > maxElementBytes) return null;
    const response = await this.request('readMemory', {memoryReference: reference, offset: 0, count});
    if (!response.success || !response.body || typeof response.body.data !== 'string') return null;
    try { return Buffer.from(response.body.data, 'base64'); } catch (_) { return null; }
  }
  async readU64(reference) {
    const bytes = await this.readBytes(reference, 8);
    if (!bytes || bytes.length !== 8) return null;
    return bytes.readBigUInt64LE(0);
  }
  async stringSummary(reference) {
    const header = await this.readBytes(reference, 16);
    if (!header || header.length !== 16) return null;
    const length = header.readBigUInt64LE(0);
    const data = header.readBigUInt64LE(8);
    if (length > BigInt(maxStringUnits)) return 'string (length=' + length.toString() + ', display truncated)';
    const bytes = await this.readBytes(hex(data), Number(length) * 2);
    if (!bytes) return null;
    return displayString(bytes);
  }
  async collectionSummary(reference, collection) {
    const header = await this.readBytes(reference, 32);
    if (!header || header.length !== 32) return null;
    const length = header.readBigUInt64LE(0);
    const width = header.readBigUInt64LE(16);
    const data = header.readBigUInt64LE(24);
    const base = elementType(collection);
    const count = Number(length > BigInt(maxCollectionItems) ? BigInt(maxCollectionItems) : length);
    const bytesWanted = Math.min(count * Number(width > BigInt(64) ? BigInt(64) : width), maxElementBytes);
    if (bytesWanted <= 0) return null;
    const bytes = await this.readBytes(hex(data), bytesWanted);
    if (!bytes) return null;
    let items = [];
    for (let index = 0; index < count; index += 1) {
      const offset = index * Number(width);
      if (offset + Number(width) > bytes.length) break;
      if (base === 'string') {
        const pointer = bytes.readBigUInt64LE(offset);
        const text = await this.stringSummary(hex(pointer));
        items.push(text || hex(pointer));
      } else if (base === 'bool') {
        items.push(bytes[offset] === 0 ? 'false' : 'true');
      } else if (base === 'f64' || base === 'float' || base === 'number') {
        items.push(String(bytes.readDoubleLE(offset)));
      } else if (base === 'i64' || base === 'u64') {
        items.push((base === 'i64' ? bytes.readBigInt64LE(offset) : bytes.readBigUInt64LE(offset)).toString());
      } else if (base !== null && (base.endsWith('[]') || base.endsWith('[ ]'))) {
        const pointer = bytes.readBigUInt64LE(offset);
        items.push('array@' + hex(pointer));
      } else if (base !== null && /^(int|i8|i16|i32|u8|u16|u32|integer)$/.test(base)) {
        items.push(String(bytes.readInt32LE(offset)));
      } else {
        items.push('0x' + bytes.subarray(offset, offset + Math.min(8, Number(width))).toString('hex'));
      }
    }
    if (length > BigInt(count)) items.push('…');
    return '[' + items.join(', ') + '] (length=' + length.toString() + ')';
  }
  async enrichVariables(variables) {
    for (const variable of variables) {
      const type = parseType(variable.type);
      if (!type) continue;
      const reference = address(variable.value);
      if (reference === null) continue;
      let summary = null;
      if (type === 'string') summary = await this.stringSummary(variable.value);
      else if (type.endsWith('[]')) summary = await this.collectionSummary(variable.value, type);
      if (summary) variable.value = summary;
    }
  }
}

const [adapter, ...adapterArgs] = process.argv.slice(2);
if (!adapter) { process.stderr.write('usage: dap-views.cjs <adapter> [args]\n'); process.exit(2); }
const child = spawn(adapter, adapterArgs, {stdio:['pipe','pipe','inherit']});
const views = new Views(child);
new Reader(process.stdin, message => {
  if (message.type !== 'request') return;
  const requestSeq = views.nextRequest;
  views.nextRequest += 1;
  views.pending.set(requestSeq, {forward:true, clientSeq: message.seq, command: message.command});
  write(child.stdin, {...message, seq: requestSeq});
});
child.on('exit', code => process.exit(code === null ? 1 : code));
child.on('error', error => { process.stderr.write(String(error) + '\n'); process.exit(1); });
process.stdin.on('end', () => { try { child.stdin.end(); } catch (_) {} });
