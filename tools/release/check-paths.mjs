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
  return [utf8, Buffer.from(hex), Buffer.from(hex.toUpperCase()), Buffer.from(prefix, 'utf16le')];
});
const overlap = Math.max(...patterns.map(marker => marker.length)) - 1;

export async function checkBuildPaths(filename) {
  let tail = Buffer.alloc(0);
  for await (const chunk of createReadStream(filename, { highWaterMark: 1024 * 1024 })) {
    const bytes = Buffer.concat([tail, chunk]);
    if (patterns.some(marker => bytes.includes(marker))) {
      throw new Error(`Personal build path in ${path.basename(filename)}. Build in a clean release workspace.`);
    }
    tail = bytes.subarray(Math.max(0, bytes.length - overlap));
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  if (process.argv.length < 3) throw new Error('Provide at least one file to check');
  for (const filename of process.argv.slice(2)) await checkBuildPaths(filename);
}
