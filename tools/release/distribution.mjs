import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { copyFile, mkdir, open, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../../', import.meta.url));
const notices = [
  'LICENSE', 'THIRD_PARTY.md', 'third_party/unicode/LICENSE.txt',
  'third_party/ietf/NOTICE.txt', 'third_party/mmkv/LICENSE.TXT',
];

// Check the linked x64 executable, including the stack actually recorded
// by the linker, rather than trusting the arguments in the input plan.
export async function verifyWindowsStack(file, minimum = 8 * 1024 * 1024) {
  const handle = await open(file, 'r');
  try {
    const dos = Buffer.alloc(64);
    const pe = Buffer.alloc(24 + 80);
    if ((await handle.read(dos, 0, dos.length, 0)).bytesRead !== dos.length ||
        dos.readUInt16LE(0) !== 0x5a4d ||
        (await handle.read(pe, 0, pe.length, dos.readUInt32LE(0x3c))).bytesRead !== pe.length ||
        pe.readUInt32LE(0) !== 0x4550 || pe.readUInt16LE(4) !== 0x8664 ||
        pe.readUInt16LE(20) < 80 || (pe.readUInt16LE(22) & 0x2002) !== 0x0002 ||
        pe.readUInt16LE(24) !== 0x20b) {
      throw new Error(`Invalid Windows x64 executable: ${path.basename(file)}`);
    }
    const reserve = pe.readBigUInt64LE(24 + 72);
    if (reserve < BigInt(minimum)) {
      throw new Error(`${path.basename(file)} stack reserve ${reserve} is below ${minimum} bytes`);
    }
  } finally {
    await handle.close();
  }
}

export async function stageNotices(bin) {
  for (const name of notices) {
    const output = path.join(bin, name);
    await mkdir(path.dirname(output), { recursive: true });
    await copyFile(path.join(root, name), output);
  }
}

const tar = process.platform === 'win32' ? path.join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar';

// Strip machine-specific ownership and macOS metadata even for local builds.
// ZIP does not carry the user and group fields of a tar header.
export function archiveDistribution(directory, archive) {
  const options = process.platform === 'win32' ? ['-acf']
    : process.platform === 'darwin'
      ? ['--uid', '0', '--gid', '0', '--uname', 'root', '--gname', 'root',
        '--no-mac-metadata', '--no-xattrs', '--no-acls', '--no-fflags', '-czf']
      : ['--owner=0', '--group=0', '--numeric-owner', '-czf'];
  execFileSync(tar, [...options, path.resolve(archive), 'bin'], {
    cwd: directory, env: { ...process.env, COPYFILE_DISABLE: '1' },
  });
}

// Verify the final archive, including the Windows ZIP, before it can be uploaded.
export async function verifyNotices(archive) {
  for (const name of notices) {
    const actual = execFileSync(tar, ['-xOf', archive, 'bin/' + name]);
    if (!actual.equals(await readFile(path.join(root, name)))) {
      throw new Error('Missing or changed license notice in the distribution: ' + name);
    }
  }
}

// This is the same byte-for-byte check used by the installed CLI. Run it
// before exporting compiler IR, even when the compiler version is unchanged.
export async function verifySdkCatalog(standard, catalog = path.join(root, 'compiler/sdk/catalog_data.te')) {
  const manifest = await readFile(path.join(standard, '.teyra-standard-bundle.json'));
  const actual = createHash('sha256').update(manifest).digest('hex');
  const text = await readFile(catalog, 'utf8');
  const pins = [...text.matchAll(/^export const SDK_MANIFEST = "([a-f0-9]{64})";\r?$/gm)];
  if (pins.length !== 1 || pins[0][1] !== actual) {
    throw new Error('SDK catalog and standard bundle differ. Refresh the SDK snapshot and regenerate ' +
      'compiler/sdk/catalog_data.te as described in CONTRIBUTING.md.');
  }
}

export async function stageStandard(source, destination) {
  const manifestName = '.teyra-standard-bundle.json';
  const data = await readFile(path.join(source, manifestName));
  const manifest = JSON.parse(data);
  if (manifest.kind !== 'teyra-standard-bundle' || manifest.version !== 1 ||
      !Array.isArray(manifest.modules) || !manifest.modules.length) {
    throw new Error('Invalid or empty standard bundle');
  }
  const seen = new Set();
  for (const { source: filename, sha256 } of manifest.modules) {
    if (typeof filename !== 'string' || !/^[a-zA-Z0-9_./-]+\.te$/.test(filename) ||
        filename.split('/').some(part => !part || part === '.' || part === '..') || seen.has(filename)) {
      throw new Error('Invalid or duplicate standard module path');
    }
    seen.add(filename);
    const bytes = await readFile(path.join(source, filename));
    if (createHash('sha256').update(bytes).digest('hex') !== sha256) {
      throw new Error('Standard source does not match the manifest: ' + filename);
    }
    const out = path.join(destination, filename);
    await mkdir(path.dirname(out), { recursive: true });
    await writeFile(out, bytes, { flag: 'wx' });
  }
  await writeFile(path.join(destination, manifestName), data, { flag: 'wx' });
}
