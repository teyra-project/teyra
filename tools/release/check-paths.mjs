// Module identities in native symbol tables can include hex-encoded paths.
// Check private build inputs as well as executables, without logging the path.
import { createReadStream } from 'node:fs';
import { homedir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const home = homedir();
const prefixes = new Map([
  ['/Users' + '/', 'user profile'],
  ['/home/', 'Linux home'],
  ['\\Users\\', 'Windows profile'],
  ['\\users\\', 'Windows profile'],
  ['/var/folders/', 'macOS temporary directory'],
]);
if (home && home !== path.parse(home).root) {
  for (const prefix of [home + path.sep, home.replaceAll('\\', '/') + '/']) {
    if (!prefixes.has(prefix)) prefixes.set(prefix, 'build account home');
  }
}
const patterns = [...prefixes].flatMap(([prefix, kind]) => {
  const utf8 = Buffer.from(prefix);
  const hex = utf8.toString('hex');
  return [
    { bytes: utf8, width: 1 },
    { bytes: Buffer.from(hex), width: 2, hex: true },
    { bytes: Buffer.from(hex.toUpperCase()), width: 2, hex: true },
    { bytes: Buffer.from(prefix, 'utf16le'), width: 2 },
  ].map(pattern => ({ ...pattern, kind, checkRoot: prefix === '/home/' }));
});
const overlap = Math.max(...patterns.map(marker => marker.bytes.length + marker.width));

function matchOffset(bytes, marker, previous) {
  // The bundled project template has a relative screens/home/view directory.
  // An absolute Linux home starts at a boundary, including after LLVM's colon.
  let offset = Math.max(0, previous - marker.bytes.length + 1);
  for (;;) {
    const at = bytes.indexOf(marker.bytes, offset);
    if (at < 0) return -1;
    if (!marker.checkRoot || at < marker.width) return at;
    const code = marker.hex
      ? Number.parseInt(bytes.toString('ascii', at - 2, at), 16)
      : bytes[at - marker.width];
    if (!/[a-z0-9_.-]/i.test(String.fromCharCode(code))) return at;
    offset = at + 1;
  }
}

export async function checkBuildPaths(filename) {
  let tail = Buffer.alloc(0);
  let consumed = 0;
  for await (const chunk of createReadStream(filename, { highWaterMark: 1024 * 1024 })) {
    const bytes = Buffer.concat([tail, chunk]);
    for (const marker of patterns) {
      const at = matchOffset(bytes, marker, tail.length);
      if (at < 0) continue;
      // The path, its encoded prefix and surrounding bytes may all identify a user.
      const encoding = marker.hex ? 'hex' : marker.width === 2 ? 'UTF-16LE' : 'UTF-8';
      const offset = consumed - tail.length + at;
      throw new Error(`Personal build path in ${path.basename(filename)} (${marker.kind}, ${encoding}, byte ${offset}). ` +
        'Build in a clean release workspace.');
    }
    consumed += chunk.length;
    tail = bytes.subarray(Math.max(0, bytes.length - overlap));
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  if (process.argv.length < 3) throw new Error('Provide at least one file to check');
  for (const filename of process.argv.slice(2)) await checkBuildPaths(filename);
}
