'use strict';
// DAP middleware that keeps the native LLDB/GDB adapter authoritative and adds
// bounded read-only string/collection/record/Future summaries for Veyra values.
// It never evaluates source, never writes target memory, and never invents a
// value when the native adapter or target memory cannot answer.
const {spawn} = require('node:child_process');
const fs = require('node:fs');

const maxFrames = 8 * 1024 * 1024;
const maxStringUnits = 4096;
const maxCollectionItems = 16;
const maxElementBytes = 2048;
const maxLayoutFiles = 64;
const maxLayoutBytes = 1024 * 1024;
const syntheticBase = 2000000000;
// 64-bit Veyra ABI: VShared header is five eight-byte words; alignof(max_align_t)
// rounds the payload to offset 48. _Completion variant 1 is Pending, 2 Ready
// (payload is Shared<T>) and 3 Cancelled.
const sharedDataOffset = 48;
const futureCompletionOffset = 0;
const futurePayloadOffset = 8;
const completionReady = 2n;
const completionCancelled = 3n;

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
function futurePayload(type) {
  const match = /^(?:std\/tasks\.)?Future\s*<(.+)>$/.exec(type);
  return match ? match[1] : null;
}
function displayString(bytes) {
  if (bytes.length % 2 !== 0) return null;
  let text = '';
  for (let i = 0; i < bytes.length; i += 2) text += String.fromCharCode(bytes.readUInt16LE(i));
  const units = text.length;
  const printable = text.replace(/[\u0000-\u001f\u007f-\u009f]/g, unit => '\\u' + unit.charCodeAt(0).toString(16).padStart(4, '0'));
  return '“' + printable + '” (length=' + units + ')';
}
function scalarWidth(type) {
  if (type === 'string') return 16;
  if (type === 'bool' || /^(u?int|u?i8|u?i16|u?i32|u?i64|u(8|16|32|64)|i(8|16|32|64)|usize|isize|f32|f64|float|number|integer)$/.test(type)) return 8;
  if (type.endsWith('[]') || type.endsWith('[ ]') || type === 'function' || type.startsWith('fn(')) return 32;
  return null;
}
// Bounded lexical record layout extraction. Generic records, unions, enums,
// computed aliases and nested braces are deliberately skipped: those fall back
// to the native adapter's raw value instead of a guessed layout.
function parseLayouts(text) {
  const result = new Map();
  if (typeof text !== 'string' || text.length === 0 || text.length > maxLayoutBytes) return result;
  const clean = text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
  const pattern = /\bstruct\s+([A-Za-z_][A-Za-z0-9_]*)\s*(<[^{};]*>)?\s*\{([^{}]*)\}/g;
  let match;
  while ((match = pattern.exec(clean)) !== null) {
    if (match[2]) continue;
    const name = match[1];
    let body = match[3].trim();
    if (body.length === 0) { result.set(name, {fields: [], size: 0}); continue; }
    const fields = [];
    let valid = true;
    for (const part of body.split(';')) {
      const item = part.trim();
      if (item.length === 0) continue;
      if (/^(export|private|public|internal|readonly|static)\b/.test(item)) continue;
      const field = /^([A-Za-z_][A-Za-z0-9_]*)\s*:\s*([A-Za-z_][A-Za-z0-9_]*(?:\[\])?(?:\s*<[^=;]*>)?)/.exec(item);
      if (!field) { valid = false; break; }
      fields.push({name: field[1], type: field[2].replace(/\s+/g, '')});
    }
    if (valid) result.set(name, {fields, size: null});
  }
  return result;
}
function layoutSize(layouts, type, seen = new Set()) {
  if (scalarWidth(type) !== null) return scalarWidth(type);
  if (seen.has(type)) return null;
  const layout = layouts.get(type);
  if (!layout) return null;
  if (layout.size !== null) return layout.size;
  seen.add(type);
  let size = 0;
  for (const field of layout.fields) {
    const width = layoutSize(layouts, field.type, seen);
    if (width === null) { seen.delete(type); return null; }
    size += width;
  }
  seen.delete(type);
  layout.size = size;
  layout.offsets = [];
  let offset = 0;
  for (const field of layout.fields) {
    layout.offsets.push(offset);
    offset += layoutSize(layouts, field.type, new Set());
  }
  return size;
}
function recordLayout(layouts, type) {
  if (!layouts.has(type)) return null;
  const size = layoutSize(layouts, type);
  if (size === null || !layouts.get(type).offsets) return null;
  return layouts.get(type);
}

class Views {
  constructor(child) {
    this.child = child;
    this.nextRequest = 1000000;
    this.nextOut = 1;
    this.nextSynthetic = syntheticBase;
    this.pending = new Map();
    this.enrichment = new Map();
    this.synthetic = new Map();
    this.layouts = new Map();
    this.layoutFiles = 0;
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
  async arrayHeader(reference) {
    const header = await this.readBytes(reference, 32);
    if (!header || header.length !== 32) return null;
    return {length: header.readBigUInt64LE(0), width: header.readBigUInt64LE(16), data: header.readBigUInt64LE(24)};
  }
  async elementValue(type, reference, offset) {
    if (type === 'string') {
      const pointer = await this.readU64(hex(reference + BigInt(offset)));
      return pointer === null ? null : await this.stringSummary(hex(pointer));
    }
    if (type === 'bool') {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 1);
      return bytes && bytes.length === 1 ? (bytes[0] === 0 ? 'false' : 'true') : null;
    }
    if (type === 'f64' || type === 'float') {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 8);
      return bytes && bytes.length === 8 ? String(bytes.readDoubleLE(0)) : null;
    }
    if (type === 'f32') {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 4);
      return bytes && bytes.length === 4 ? String(bytes.readFloatLE(0)) : null;
    }
    if (type === 'i64' || type === 'isize') {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 8);
      return bytes && bytes.length === 8 ? bytes.readBigInt64LE(0).toString() : null;
    }
    if (type === 'u64' || type === 'usize') {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 8);
      return bytes && bytes.length === 8 ? bytes.readBigUInt64LE(0).toString() : null;
    }
    if (/^(int|i8|i16|i32|u8|u16|u32|integer|number)$/.test(type)) {
      const bytes = await this.readBytes(hex(reference + BigInt(offset)), 4);
      return bytes && bytes.length === 4 ? String(bytes.readInt32LE(0)) : null;
    }
    if (type.endsWith('[]') || type.endsWith('[ ]')) {
      const header = await this.arrayHeader(hex(reference + BigInt(offset)));
      return header ? 'array@' + hex(header.data) + ' (length=' + header.length.toString() + ')' : null;
    }
    const layout = recordLayout(this.layouts, type);
    if (layout) return await this.recordSummary(type, hex(reference + BigInt(offset)));
    return null;
  }
  async recordSummary(type, reference) {
    const layout = recordLayout(this.layouts, type);
    const base = address(reference);
    if (!layout || base === null) return null;
    const items = [];
    for (let index = 0; index < layout.fields.length; index += 1) {
      const field = layout.fields[index];
      const value = await this.elementValue(field.type, base, layout.offsets[index]);
      if (value === null) return null;
      items.push(field.name + '=' + value);
    }
    return '{' + items.join(', ') + '}';
  }
  async collectionSummary(reference, collection) {
    const header = await this.arrayHeader(reference);
    if (!header) return null;
    const base = elementType(collection);
    const count = Number(header.length > BigInt(maxCollectionItems) ? BigInt(maxCollectionItems) : header.length);
    const width = Number(header.width > BigInt(64) ? BigInt(64) : header.width);
    const bytesWanted = Math.min(count * width, maxElementBytes);
    if (bytesWanted <= 0) return null;
    const bytes = await this.readBytes(hex(header.data), bytesWanted);
    if (!bytes) return null;
    const items = [];
    for (let index = 0; index < count; index += 1) {
      const offset = index * width;
      if (offset + width > bytes.length) break;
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
      } else if (base !== null && recordLayout(this.layouts, base)) {
        const value = await this.recordSummary(base, hex(header.data + BigInt(offset)));
        items.push(value || '0x' + bytes.subarray(offset, offset + Math.min(8, width)).toString('hex'));
      } else {
        items.push('0x' + bytes.subarray(offset, offset + Math.min(8, width)).toString('hex'));
      }
    }
    if (header.length > BigInt(count)) items.push('…');
    return '[' + items.join(', ') + '] (length=' + header.length.toString() + ')';
  }
  async futureSummary(reference, type) {
    const base = address(reference);
    if (base === null) return null;
    const header = await this.readBytes(hex(base + BigInt(sharedDataOffset)), 16);
    if (!header || header.length !== 16) return null;
    const variant = header.readBigUInt64LE(futureCompletionOffset);
    if (variant === completionCancelled) return 'Future<' + type + '> (cancelled)';
    if (variant !== completionReady) return 'Future<' + type + '> (pending)';
    const shared = header.readBigUInt64LE(futurePayloadOffset);
    if (shared === 0n) return 'Future<' + type + '> (ready, empty payload)';
    const payloadReference = hex(shared + BigInt(sharedDataOffset));
    let value = null;
    if (type === 'string') value = await this.stringSummary(payloadReference);
    else if (type === 'bool') {
      const bytes = await this.readBytes(payloadReference, 1);
      value = bytes && bytes.length === 1 ? (bytes[0] === 0 ? 'false' : 'true') : null;
    } else if (type === 'i64' || type === 'isize') {
      const bytes = await this.readBytes(payloadReference, 8);
      value = bytes && bytes.length === 8 ? bytes.readBigInt64LE(0).toString() : null;
    } else if (type === 'u64' || type === 'usize') {
      const bytes = await this.readBytes(payloadReference, 8);
      value = bytes && bytes.length === 8 ? bytes.readBigUInt64LE(0).toString() : null;
    } else if (/^(int|i8|i16|i32|u8|u16|u32|integer|number)$/.test(type)) {
      const bytes = await this.readBytes(payloadReference, 4);
      value = bytes && bytes.length === 4 ? String(bytes.readInt32LE(0)) : null;
    } else if (recordLayout(this.layouts, type)) {
      value = await this.recordSummary(type, payloadReference);
    }
    return 'Future<' + type + '> (ready' + (value === null ? '' : ': ' + value) + ')';
  }
  async enrichVariables(variables) {
    for (const variable of variables) {
      const type = parseType(variable.type);
      if (!type) continue;
      const reference = address(variable.value);
      if (reference === null) continue;
      let summary = null;
      const future = futurePayload(type);
      if (future !== null) {
        summary = await this.futureSummary(variable.value, future);
      } else if (type === 'string') {
        summary = await this.stringSummary(variable.value);
      } else if (type.endsWith('[]')) {
        summary = await this.collectionSummary(variable.value, type);
        const element = elementType(type);
        if (summary !== null && element !== null && recordLayout(this.layouts, element)) {
          variable.variablesReference = this.syntheticRecordArray(variable.value, element);
        }
      } else if (recordLayout(this.layouts, type)) {
        summary = await this.recordSummary(type, variable.value);
        if (summary !== null) variable.variablesReference = this.syntheticRecord(type, variable.value);
      }
      if (summary) variable.value = summary;
    }
  }
  syntheticRecordArray(reference, element) {
    const id = this.nextSynthetic;
    this.nextSynthetic += 1;
    this.synthetic.set(id, {kind: 'array', reference, element});
    return id;
  }
  syntheticRecord(type, reference) {
    const id = this.nextSynthetic;
    this.nextSynthetic += 1;
    this.synthetic.set(id, {kind: 'record', reference, type});
    return id;
  }
  async syntheticVariables(descriptor) {
    const result = [];
    if (descriptor.kind === 'array') {
      const base = address(descriptor.reference);
      const header = base === null ? null : await this.arrayHeader(descriptor.reference);
      if (!header) return result;
      const layout = recordLayout(this.layouts, descriptor.element);
      if (!layout) return result;
      const count = Number(header.length > BigInt(maxCollectionItems) ? BigInt(maxCollectionItems) : header.length);
      for (let index = 0; index < count; index += 1) {
        const elementReference = hex(header.data + BigInt(index) * header.width);
        const value = await this.recordSummary(descriptor.element, elementReference);
        result.push({
          name: '[' + index + ']', type: descriptor.element, value: value || '<unreadable>',
          variablesReference: this.syntheticRecord(descriptor.element, elementReference)
        });
      }
      return result;
    }
    if (descriptor.kind === 'record') {
      const base = address(descriptor.reference);
      const layout = recordLayout(this.layouts, descriptor.type);
      if (base === null || !layout) return result;
      for (let index = 0; index < layout.fields.length; index += 1) {
        const field = layout.fields[index];
        const value = await this.elementValue(field.type, base, layout.offsets[index]);
        result.push({name: field.name, type: field.type, value: value === null ? '<unreadable>' : value, variablesReference: 0});
      }
    }
    return result;
  }
  captureLayouts(path) {
    if (typeof path !== 'string' || !path.endsWith('.ve') || this.layoutFiles >= maxLayoutFiles) return;
    let text = '';
    try { text = fs.readFileSync(path, 'utf8'); } catch (_) { return; }
    this.layoutFiles += 1;
    for (const [name, layout] of parseLayouts(text)) {
      if (!this.layouts.has(name)) this.layouts.set(name, layout);
    }
  }
}

if (require.main === module) {
  const [adapter, ...adapterArgs] = process.argv.slice(2);
  if (!adapter) { process.stderr.write('usage: dap-views.cjs <adapter> [args]\n'); process.exit(2); }
  const child = spawn(adapter, adapterArgs, {stdio:['pipe','pipe','inherit']});
  const views = new Views(child);
  new Reader(process.stdin, message => {
    if (message.type !== 'request') return;
    if (message.command === 'launch' && message.arguments) views.captureLayouts(message.arguments.program);
    if (message.command === 'setBreakpoints' && message.arguments?.source) views.captureLayouts(message.arguments.source.path);
    if (message.command === 'variables' && message.arguments && views.synthetic.has(message.arguments.variablesReference)) {
      const descriptor = views.synthetic.get(message.arguments.variablesReference);
      views.syntheticVariables(descriptor).then(variables => {
        write(process.stdout, {seq: views.nextSequence(), type: 'response', request_seq: message.seq, success: true, command: 'variables', body: {variables}});
      }).catch(() => {
        write(process.stdout, {seq: views.nextSequence(), type: 'response', request_seq: message.seq, success: true, command: 'variables', body: {variables: []}});
      });
      return;
    }
    const requestSeq = views.nextRequest;
    views.nextRequest += 1;
    views.pending.set(requestSeq, {forward:true, clientSeq: message.seq, command: message.command});
    write(child.stdin, {...message, seq: requestSeq});
  });
  child.on('exit', code => process.exit(code === null ? 1 : code));
  child.on('error', error => { process.stderr.write(String(error) + '\n'); process.exit(1); });
  process.stdin.on('end', () => { try { child.stdin.end(); } catch (_) {} });
}

module.exports = {Views, Reader, write, parseLayouts, recordLayout, layoutSize, parseType, elementType, futurePayload, displayString, sharedDataOffset, completionReady, completionCancelled};
