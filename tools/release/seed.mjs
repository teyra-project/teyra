// A source checkout must be buildable without a private release or developer cache.
// Update the seed only after a published build has passed the bootstrap gate.
import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { copyFile, mkdir, mkdtemp, rename, rm, rmdir } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

// The two macOS packagings have identical files and distinct tar metadata.
// Pin both so this tag also builds from a verified offline copy.
export const version = 'v0.106.0-preview.6';
const checksums = new Map([
  ['linux-arm64', ['60e0fb9e2092f29b84fe15491b4813cf4035b576b4fca5f1151e3c9598bca7a1']],
  ['linux-x64', ['8b0b715e1d3002036638508c8ec851a838f441cdab83001b8b803c0a7f648e7b']],
  ['macos-arm64', [
    'f90eac0b681a288b67d45dfb8bf64f2d36046a86627bddcd37a61d31f4b2ae34',
    '0096cbcfd99a8194fb65e9cabc08615b2f7eb8f09f5046fe19083c9dc01cc720',
  ]],
  ['macos-x64', [
    '7f6465827b12a4db8a1221c34d9216ec7b1751a56b002003ae2033c292a7975e',
    '6917aa2e0727fd94c2285629015cedefb9401164538d4adb97b2c31a146a86f7',
  ]],
  ['windows-x64', ['8a8292193cda4c0eb41c47a83c929e56337d081e92835bc63aa57b349e9b4ac9']],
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
