// Module identities in native symbol tables can include hex-encoded paths.
// Check private build inputs as well as executables, without logging the path.
import { createReadStream } from 'node:fs';
import { homedir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const home = homedir();
const prefixes = ['/Users' + '/', '/home/', '\\Users\\', '/var/folders/'];
if (home && home !== path.parse(home).root) {
  prefixes.push(home + path.sep, home.replaceAll('\\', '/') + '/');
}
const patterns = [...new Set(prefixes)].flatMap(prefix => {
  const utf8 = Buffer.from(prefix);
  const hex = utf8.toString('hex');
  return [
    { bytes: utf8, width: 1 },
    { bytes: Buffer.from(hex), width: 2, hex: true },
    { bytes: Buffer.from(hex.toUpperCase()), width: 2, hex: true },
    { bytes: Buffer.from(prefix, 'utf16le'), width: 2 },
  ].map(pattern => ({ ...pattern, checkRoot: prefix === '/home/' }));
});
const overlap = Math.max(...patterns.map(marker => marker.bytes.length + marker.width));

function matches(bytes, marker, previous) {
  // The bundled project template has a relative screens/home/view directory.
  // An absolute Linux home starts at a boundary, including after LLVM's colon.
  let offset = Math.max(0, previous - marker.bytes.length + 1);
  for (;;) {
    const at = bytes.indexOf(marker.bytes, offset);
    if (at < 0) return false;
    if (!marker.checkRoot || at < marker.width) return true;
    const code = marker.hex
      ? Number.parseInt(bytes.toString('ascii', at - 2, at), 16)
      : bytes[at - marker.width];
    if (!/[a-z0-9_.-]/i.test(String.fromCharCode(code))) return true;
    offset = at + 1;
  }
}

export async function checkBuildPaths(filename) {
  let tail = Buffer.alloc(0);
  for await (const chunk of createReadStream(filename, { highWaterMark: 1024 * 1024 })) {
    const bytes = Buffer.concat([tail, chunk]);
    if (patterns.some(marker => matches(bytes, marker, tail.length))) {
      throw new Error(`Personal build path in ${path.basename(filename)}. Build in a clean release workspace.`);
    }
    tail = bytes.subarray(Math.max(0, bytes.length - overlap));
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  if (process.argv.length < 3) throw new Error('Provide at least one file to check');
  for (const filename of process.argv.slice(2)) await checkBuildPaths(filename);
}
