// A source checkout must be buildable without a private release or developer cache.
// Update the seed only after a published build has passed the bootstrap gate.
import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { copyFile, mkdir, mkdtemp, rename, rm, rmdir } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const version = 'v0.106.0-preview.7';
const checksums = new Map([
  ['linux-arm64', ['bd89a6bcc019e98905167ad59baf564dc7eb46232c3e18d821b6cd9423237071']],
  ['linux-x64', ['4c64e14316736d1f4dde0b6d364fdc9084f27eee12758708f45ec774a30d59a4']],
  ['macos-arm64', ['86bfd3dc7de52f192deb200c442323b9644b78911619622e98e9751ddec071ec']],
  ['macos-x64', ['d9c656f38db63dd10dc47fc81fef764ad8906188fc9230e2deab2a6bf49b50e0']],
  ['windows-x64', ['880ede01f34e3a63b9203e7e98c80b42f154d51f13d8d5688f85e11b7aa38be0']],
]);

export function seedAsset(os = process.platform, arch = process.arch) {
  const system = { darwin: 'macos', win32: 'windows', linux: 'linux' }[os];
  const platform = `${system}-${arch}`;
  const digests = checksums.get(platform);
  if (!digests) throw new Error(`No bootstrap compiler for ${os}/${arch}`);
  const filename = `teyra-${platform}.${os === 'win32' ? 'zip' : 'tar.gz'}`;
  return { filename, digests: [...digests], url: `https://movpushmov.dev/teyra-language/releases/${version}/${filename}` };
}

export async function unpackSeed(directory, localArchive) {
  const target = path.resolve(directory);
  const parent = path.dirname(target);
  const { filename, url, digests } = seedAsset();
  await mkdir(parent, { recursive: true });
  const stage = await mkdtemp(path.join(parent, '.seed-'));
  try {
    // Hash the private copy that tar will read, including for offline builds.
    const archive = path.join(stage, filename);
    if (localArchive) {
      await copyFile(localArchive, archive);
    } else {
      execFileSync('curl', ['-q', '--proto', '=https', '--proto-redir', '=https', '--tlsv1.2',
        '--fail', '--silent', '--show-error', '--location', '--retry', '2', '--max-time', '300',
        '--output', archive, url], { stdio: 'inherit' });
    }
    const sha = createHash('sha256');
    for await (const chunk of createReadStream(archive)) sha.update(chunk);
    if (!digests.includes(sha.digest('hex'))) throw new Error(`Checksum mismatch for ${filename} (${version})`);
    const windows = process.platform === 'win32';
    const tar = windows ? path.join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar';
    execFileSync(tar, ['-xf', archive, '-C', stage, 'bin'], { stdio: 'inherit' });
    const executable = windows ? 'teyra.exe' : 'teyra';
    execFileSync(path.join(stage, 'bin', executable), ['--version'], { cwd: stage, stdio: 'inherit' });
    // Refuse even an empty existing destination. Never replace a user's compiler.
    await mkdir(target);
    try {
      await rename(path.join(stage, 'bin'), path.join(target, 'bin'));
    } catch (error) {
      await rmdir(target).catch(() => {});
      throw error;
    }
    return path.join(target, 'bin', executable);
  } finally {
    await rm(stage, { recursive: true, force: true });
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [directory, archive, ...extra] = process.argv.slice(2);
  if (!directory || extra.length) throw new Error('Usage: node tools/release/seed.mjs <new-directory> [local-archive]');
  console.log(`Bootstrapping from ${version} (${seedAsset().filename})`);
  console.log(await unpackSeed(directory, archive));
}
