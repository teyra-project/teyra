import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { copyFile, mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const scripts = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(scripts, '../..');
const platforms = ['macos-arm64', 'macos-x64', 'linux-arm64', 'linux-x64', 'windows-x64'];
const appleTargets = {
  'macos-arm64': 'aarch64-apple-macosx14.0',
  'macos-x64': 'x86_64-apple-macosx14.0',
};
const nameOf = platform => `teyra-${platform}.${platform.startsWith('windows-') ? 'zip' : 'tar.gz'}`;

function run(program, args, cwd, env = process.env) {
  const result = spawnSync(program, args, { cwd, env, stdio: 'inherit' });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`${program} exited with status ${result.status}`);
}

async function verifyTag(tag) {
  const versionSource = await readFile(path.join(root, 'compiler/version.te'), 'utf8');
  const version = /export const COMPILER_VERSION = "([0-9]+\.[0-9]+\.[0-9]+)";/.exec(versionSource)?.[1];
  if (!version || !/^v[0-9]+\.[0-9]+\.[0-9]+-preview\.[1-9][0-9]*$/.test(tag) ||
      !tag.startsWith(`v${version}-preview.`)) {
    throw new Error('The release tag must be v<compiler version>-preview.<number>');
  }
}

async function stageStandard(source, destination) {
  const manifestName = '.teyra-standard-bundle.json';
  const manifest = JSON.parse(await readFile(path.join(source, manifestName), 'utf8'));
  for (const module of manifest.modules) {
    const filename = module.source;
    if (!/^[a-zA-Z0-9_./-]+\.te$/.test(filename) || filename.split('/').some(part => !part || part === '.' || part === '..')) {
      throw new Error('Invalid standard module path');
    }
    const out = path.join(destination, filename);
    await mkdir(path.dirname(out), { recursive: true });
    await copyFile(path.join(source, filename), out);
  }
  await copyFile(path.join(source, manifestName), path.join(destination, manifestName));
}

function buildCompanions(compiler, bin, platform, targetArgs) {
  const windows = platform.startsWith('windows-');
  const apple = platform.startsWith('macos-');
  const lsp = path.join(bin, windows ? 'teyra-lsp.exe' : 'teyra-lsp');
  run(compiler, ['build', 'extensions/jsx/lsp.te', '--prod', '-o', lsp, ...targetArgs], root);

  const serviceName = apple ? 'libteyra_ui_native.dylib' : windows ? 'teyra_ui_native.dll' : 'libteyra_ui_native.so';
  const service = path.join(bin, serviceName);
  const serviceSource = `native/ui/${apple ? 'appkit' : 'desktop'}/service.te`;
  run(compiler, ['build', serviceSource, '--lib', '--prod', '-o', service, ...targetArgs], root);
  if (apple) {
    const arch = platform === 'macos-arm64' ? 'arm64' : 'x86_64';
    run('sh', ['native/gpu/build_metal.sh', bin, '--library-only', `--arch=${arch}`], root);
  }
}

function smokeLanguageServer(compiler, cwd) {
  const messages = [
    { jsonrpc: '2.0', id: 1, method: 'initialize', params: { capabilities: {} } },
    { jsonrpc: '2.0', method: 'initialized', params: {} },
    { jsonrpc: '2.0', id: 2, method: 'shutdown' },
    { jsonrpc: '2.0', method: 'exit' },
  ];
  const input = messages.map(message => {
    const json = JSON.stringify(message);
    return `Content-Length: ${Buffer.byteLength(json)}\r\n\r\n${json}`;
  }).join('');
  const result = spawnSync(compiler, ['lsp', '--stdio'], { cwd, input, encoding: 'utf8', timeout: 30_000 });
  if (result.error) throw result.error;
  if (result.status !== 0 || !result.stdout.includes('"capabilities"')) {
    throw new Error('Language server did not initialize: ' + result.stderr);
  }
}

async function packageCompiler(platform, inputs, standard, output) {
  if (!platforms.includes(platform)) throw new Error(`Unsupported release target ${platform}`);
  const windows = platform.startsWith('windows-');
  const targetArgs = appleTargets[platform] ? ['--target', appleTargets[platform]] : [];
  const plan = JSON.parse(await readFile(path.join(inputs, 'build-plan.json'), 'utf8'));
  for (const step of plan) {
    if (!['clang', 'dsymutil'].includes(step.program) || !step.arguments.every(arg => typeof arg === 'string')) {
      throw new Error('Invalid release build command');
    }
    const args = step.arguments;
    if (windows && step.program === 'clang' && !args.includes('-c')) {
      args.push('-Xlinker', '/STACK:67108864');
    }
    run(step.program, args, inputs);
  }
  const staging = await mkdtemp(path.join(tmpdir(), 'teyra-package-'));
  try {
    const bin = path.join(staging, 'bin');
    await mkdir(bin);
    const executable = windows ? 'teyra.exe' : 'teyra';
    const compiler = path.join(bin, executable);
    await copyFile(path.join(inputs, executable), compiler);
    await stageStandard(standard, path.join(bin, 'std'));
    buildCompanions(compiler, bin, platform, targetArgs);
    const installer = windows ? 'install.ps1' : 'install.sh';
    await copyFile(path.join(scripts, installer), path.join(bin, windows ? 'teyra-update.ps1' : 'teyra-update.sh'));

    run(compiler, ['--version'], staging);
    await writeFile(path.join(staging, 'hello.te'), 'import { print } from "std/io";\nimport { toString } from "std/text";\n\nfn main() {\n    print("Teyra Release Preview: " + toString(42));\n}\n');
    run(compiler, ['check', 'hello.te', ...targetArgs], staging, { ...process.env, TEYRA_STD_BUNDLE: path.join(bin, 'std') });
    run(compiler, ['fmt', 'hello.te'], staging);
    run(compiler, ['lint', 'hello.te'], staging);
    smokeLanguageServer(compiler, staging);
    run(compiler, ['run', 'hello.te', '--prod', ...targetArgs], staging);
    await mkdir(output, { recursive: true });
    const archive = path.resolve(output, nameOf(platform));
    if (windows) {
      run(path.join(process.env.SystemRoot, 'System32', 'tar.exe'), ['-acf', archive, 'bin'], staging);
    } else {
      run('tar', ['-czf', archive, 'bin'], staging);
    }
  } finally {
    await rm(staging, { recursive: true, force: true });
  }
}

async function publishManifest(directory, version) {
  await verifyTag(version);
  const records = [];
  for (const target of platforms) {
    const name = nameOf(target);
    const sha = createHash('sha256');
    for await (const chunk of createReadStream(path.join(directory, name))) sha.update(chunk);
    records.push([target, sha.digest('hex'), name]);
  }
  await writeFile(path.join(directory, 'preview.txt'), ['teyra-preview-v1', `version ${version}`, ...records.map(row => row.join(' ')), ''].join('\n'));
  await writeFile(path.join(directory, 'SHA256SUMS'), records.map(([, digest, name]) => `${digest}  ${name}\n`).join(''));
  for (const installer of ['install.sh', 'install.ps1']) {
    await copyFile(path.join(scripts, installer), path.join(directory, installer));
  }
}

const [mode, ...args] = process.argv.slice(2);
if (mode === 'tag' && args.length === 1) await verifyTag(...args);
else if (mode === 'package' && args.length === 4) await packageCompiler(...args);
else if (mode === 'manifest' && args.length === 2) await publishManifest(...args);
else throw new Error('Usage: package.mjs tag <tag> | package <platform> <inputs> <std> <output> | manifest <directory> <tag>');
