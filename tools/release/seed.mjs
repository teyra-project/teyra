// A source checkout must be buildable without a private release or developer cache.
// Update the seed only after a published build has passed the bootstrap gate.
import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { copyFile, mkdir, mkdtemp, rename, rm, rmdir } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const version = 'v0.106.0-preview.8';
const checksums = new Map([
  ['linux-arm64', ['953f11c3c1cc669c7f69739fc9bbdba1d0789ae39a661dd45bc01491c906defa']],
  ['linux-x64', ['6e926cb3d678c614a0c6a7bf78b69249581ae01fa5045b872280552b98cab207']],
  ['macos-arm64', ['f79782fe0fa54c587c51938a895cd23efc0da3ae404546aa333d4b7d18366c27']],
  ['macos-x64', ['fccd0cee0d6dedb69af24a030bd50b36d89d51d4a15197413035c751aeb6c365']],
  ['windows-x64', ['de75e2cf9ea78ec46b5323cd780a0937f4cde88f731bff4ea0f116b57d9b8715']],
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
