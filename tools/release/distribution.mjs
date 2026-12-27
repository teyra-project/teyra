import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { copyFile, mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../../', import.meta.url));
const notices = [
  'LICENSE', 'THIRD_PARTY.md', 'third_party/unicode/LICENSE.txt',
  'third_party/ietf/NOTICE.txt', 'third_party/mmkv/LICENSE.TXT',
];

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
