// Build the Teyra host, runner and generator and the subset of wasm-tools used by the CLI.
// Both dependency trees are locked. Do not copy prebuilt upstream artifacts
// with machine-specific paths into a distributable archive.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFile, mkdir, mkdtemp, readFile, readdir, realpath, rm, writeFile } from 'node:fs/promises';
import { homedir, tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { checkBuildPaths } from './check-paths.mjs';
import { wasmKit, noticeFile } from './wasm.mjs';

const root = fileURLToPath(new URL('../../runtime/wasm-host/', import.meta.url));
const version = '1.264.0';
const sha256 = 'f7db4a720f0373203f0c037c963b969c3f64c28a498767ef413e5541d6048f2c';
const windows = process.platform === 'win32';
const tar = windows ? path.join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar';
const toolsFeatures = ['--no-default-features', '--features', 'component,validate,parse,print,metadata'];

export async function source(directory, localArchive) {
  const file = path.join(directory, 'tools.crate');
  if (localArchive) await copyFile(localArchive, file);
  else execFileSync('curl', ['-q', '--proto', '=https', '--proto-redir', '=https', '--tlsv1.2',
    '--fail', '--silent', '--show-error', '--location', '--retry', '3', '--max-time', '120',
    '--output', file, 'https://static.crates.io/crates/wasm-tools/wasm-tools-' + version + '.crate']);
  if (createHash('sha256').update(await readFile(file)).digest('hex') !== sha256) {
    throw new Error('Unexpected wasm-tools source digest');
  }
  execFileSync(tar, ['-xzf', file, '-C', directory]);
  return path.join(directory, 'wasm-tools-' + version);
}

function capture(command, args, options = {}) {
  return execFileSync(command, args, { encoding: 'utf8', maxBuffer: 64 * 1024 * 1024,
    stdio: ['ignore', 'pipe', 'inherit'], ...options }).trim();
}

// A clean runner may have rustup without a Cargo registry. Create the
// directory before resolving physical paths for source remapping.
export async function cargoDirectory(scratch, configured) {
  const directory = configured ? path.resolve(configured) : path.join(scratch, 'cargo');
  await mkdir(directory, { recursive: true });
  return directory;
}

export async function buildEnvironment(scratch, target) {
  const env = { ...process.env, CARGO_INCREMENTAL: '0', CARGO_TARGET_DIR: target,
    CARGO_HOME: await cargoDirectory(scratch, process.env.CARGO_HOME),
    CARGO_PROFILE_RELEASE_STRIP: 'symbols', CARGO_PROFILE_RELEASE_DEBUG: '0' };
  const paths = new Map();
  const add = (value, replacement) => {
    paths.set(value, replacement);
    if (windows) paths.set(value.replaceAll('\\', '/'), replacement);
  };
  // rustc applies the last matching remap first. Prefer specific directories.
  for (const [directory, replacement] of [
    [homedir(), '/build'], [env.CARGO_HOME, '/cargo'],
    [capture('rustc', ['--print', 'sysroot']), '/rust'], [path.resolve(root), '/teyra/wasm-host'],
    [path.dirname(scratch), '/tmp'], [target, '/target'],
  ]) {
    add(directory, replacement);
    add(await realpath(directory), replacement);
  }
  const flags = [...paths].map(([original, relative]) => '--remap-path-prefix=' + original + '=' + relative);
  if (windows) flags.push('-C', 'link-arg=/STACK:8388608');
  if (process.platform === 'darwin') env.MACOSX_DEPLOYMENT_TARGET = '14.0';
  env.CARGO_ENCODED_RUSTFLAGS = flags.join('\x1f');
  return env;
}

function cargo(env, cwd, args) {
  execFileSync('cargo', args, { env, cwd, stdio: 'inherit' });
}

async function notices(env, cwd, features, target, records) {
  const metadata = JSON.parse(capture('cargo', ['metadata', '--locked', '--format-version=1',
    '--filter-platform', target, ...features], { env, cwd }));
  const items = new Map(metadata.packages.map(p => [p.id, p]));
  const dependencies = new Map(metadata.resolve.nodes.map(node => [node.id,
    node.deps.filter(dep => dep.dep_kinds.some(edge => edge.kind !== 'dev')).map(dep => dep.pkg)]));
  const pending = [metadata.resolve.root];
  const seen = new Set();
  while (pending.length) {
    const id = pending.pop();
    if (seen.has(id)) continue;
    seen.add(id);
    const pkg = items.get(id);
    if (!pkg) throw new Error('Missing Cargo package information');
    pending.push(...dependencies.get(id));
    if (pkg.name === 'teyra-wasm-host') continue;
    const key = pkg.name + ' ' + pkg.version;
    if (records.has(key)) continue;
    const folder = path.dirname(pkg.manifest_path);
    const files = (await readdir(folder, { withFileTypes: true }))
      .filter(f => f.isFile() && /^(?:licen[cs]e|copying|copyright|notice)(?:[._-]|$)/i.test(f.name))
      .map(f => path.join(folder, f.name)).sort();
    if (pkg.license_file) files.push(path.resolve(folder, pkg.license_file));
    // Some Wasmtime workspace crates refer to the workspace-wide license
    // without repeating the file in each individual crate archive.
    if (!files.length && pkg.license === 'Apache-2.0 WITH LLVM-exception') {
      const revision = async dir => JSON.parse(await readFile(path.join(dir, '.cargo_vcs_info.json'), 'utf8')).git?.sha1;
      const commit = await revision(folder);
      for (const parent of metadata.packages.filter(p => ['wasmtime', 'wasm-tools'].includes(p.name))) {
        const base = path.dirname(parent.manifest_path);
        if (commit && commit === await revision(base) && pkg.license === parent.license) {
          files.push(path.join(base, 'LICENSE'));
          break;
        }
      }
    }
    // These two locked crates declare a choice of MIT or Apache-2.0 but
    // omit the license files in their crates.io tarballs. Select Apache-2.0
    // and include the complete standard license text from the same build.
    const apache = !files.length && ['auditable-serde 0.9.0', 'defmt-parser 1.0.0'].includes(key)
      && pkg.license === 'MIT OR Apache-2.0';
    if (apache) {
      const serde = metadata.packages.find(p => p.name === 'serde');
      if (serde) files.push(path.join(path.dirname(serde.manifest_path), 'LICENSE-APACHE'));
    }
    if (!files.length) throw new Error('Missing notices for ' + key);
    const copies = await Promise.all([...new Set(files)].map(f => readFile(f, 'utf8')));
    records.set(key, { license: apache ? 'Apache-2.0' : pkg.license || 'see license file', copies });
  }
}

export function noticeText(records) {
  const ids = new Map();
  let index = 'WebAssembly components distributed with Teyra\n';
  for (const name of [...records.keys()].sort()) {
    const { license, copies } = records.get(name);
    const referenced = new Set();
    for (const text of copies) {
      if (!text.trim()) throw new Error('Empty license for ' + name);
      if (!ids.has(text)) ids.set(text, ids.size + 1);
      referenced.add(ids.get(text));
    }
    index += name + ' — ' + license + ' [' + [...referenced].join(', ') + ']\n';
  }
  for (const [text, id] of ids) index += '\n[' + id + ']\n' + text + '\n';
  return index;
}

export async function distributionNotices(env, upstream, targetName = /^host: (.+)$/m.exec(capture('rustc', ['-vV']))[1].trim()) {
  const records = new Map();
  await notices(env, root, [], targetName, records);
  await notices(env, upstream, toolsFeatures, targetName, records);
  return records;
}

export async function assembleKit(platform, destination, scratch, target, records) {
  const kit = wasmKit(platform);
  const release = path.join(target, 'release');
  await mkdir(destination);
  for (const binary of Object.values(kit)) {
    const file = path.join(destination, binary);
    await copyFile(path.join(release, binary === kit.tools ? binary.slice('teyra-'.length) : binary), file);
    if (binary === kit.host && process.platform === 'darwin') {
      // LC_ID_DYLIB is a linker field, outside rustc's source remapping.
      execFileSync('install_name_tool', ['-id', '@rpath/' + kit.host, file]);
      execFileSync('codesign', ['--force', '--sign', '-', file]);
      execFileSync('codesign', ['--verify', '--strict', file]);
    }
    await checkBuildPaths(file);
  }
  const text = noticeText(records);
  await writeFile(path.join(destination, noticeFile), text);
  await checkBuildPaths(path.join(destination, noticeFile));
  const tools = path.join(destination, kit.tools);
  const generator = path.join(destination, kit.generator);
  const input = path.join(root, 'tests', 'ticket-client.wat');
  const binary = path.join(scratch, 'guest.wasm');
  execFileSync(tools, ['parse', input, '-o', binary]);
  execFileSync(tools, ['validate', binary]);
  if (!capture(generator, [binary]).includes('apiDropTicket')) throw new Error('Missing host resource binding');
  const asynchronous = path.join(scratch, 'async.wasm');
  execFileSync(tools, ['parse', path.join(root, 'tests', 'async.wat'), '-o', asynchronous]);
  if (capture(path.join(destination, kit.runner), [asynchronous, 'twice(21)']) !== '42') {
    throw new Error('The packaged runner did not resume the async component');
  }
  console.log('Verified Wasm companions and ' + records.size + ' license entries for ' + platform);
}

export async function build(platform, destination, localArchive) {
  const actual = ({ darwin: 'macos', win32: 'windows', linux: 'linux' })[process.platform] + '-' + process.arch;
  if (platform !== actual) throw new Error('Run the Wasm build on ' + platform);
  wasmKit(platform);
  const scratch = await mkdtemp(path.join(tmpdir(), 'teyra-wasm-'));
  try {
    const upstream = await source(scratch, localArchive);
    const target = process.env.TEYRA_RELEASE_CARGO_TARGET
      ? path.resolve(process.env.TEYRA_RELEASE_CARGO_TARGET) : path.join(scratch, 'target');
    await mkdir(target, { recursive: true });
    const env = await buildEnvironment(scratch, target);
    const records = await distributionNotices(env, upstream);
    cargo(env, root, ['test', '--locked', '--release', '--lib']);
    cargo(env, root, ['build', '--locked', '--release', '--lib', '--bin', 'teyra-wit-bindgen', '--bin', 'teyra-wasm-run']);
    cargo(env, upstream, ['build', '--locked', '--release', '--bin', 'wasm-tools', ...toolsFeatures]);
    await assembleKit(platform, destination, scratch, target, records);
  } finally {
    await rm(scratch, { recursive: true, force: true });
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [platform, directory, archive, ...extra] = process.argv.slice(2);
  if (!platform || !directory || extra.length) throw new Error('Usage: build-wasm.mjs platform new-directory [local-crate]');
  await build(platform, path.resolve(directory), archive);
}
