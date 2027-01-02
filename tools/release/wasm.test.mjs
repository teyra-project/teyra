import assert from 'node:assert/strict';
import { mkdir, mkdtemp, readFile, readdir, rm, stat, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import test from 'node:test';
import { cargoDirectory, noticeText, source } from './build-wasm.mjs';
import { archiveDistribution } from './distribution.mjs';
import { noticeFile, stageWasm, wasmKit, verifyWasmArchive } from './wasm.mjs';

async function workspace(t) {
  const root = await mkdtemp(path.join(tmpdir(), 'teyra wasm staging '));
  t.after(() => rm(root, { recursive: true, force: true }));
  const kit = path.join(root, 'input');
  const bin = path.join(root, 'bin');
  await mkdir(kit);
  await mkdir(bin);
  return { root, kit, bin };
}

const platforms = ['macos-arm64', 'macos-x64', 'linux-x64', 'linux-arm64', 'windows-x64'];

test('each native release contains only the matching Wasm companions and notices', async t => {
  assert.throws(() => wasmKit('windows-arm64'), /Unsupported/);
  const records = new Map(['wasmtime', 'wasm-tools', 'wit-component'].map(name =>
    [name + ' 1.0', { license: 'MIT', copies: ['identical text'] }]));
  const notices = noticeText(records);
  assert.equal(notices.match(/identical text/g).length, 1);
  assert.throws(() => noticeText(new Map([['package', { copies: [''] }]])), /Empty/);
  for (const platform of platforms) {
    const { root, kit, bin } = await workspace(t);
    const names = wasmKit(platform);
    const suffix = platform === 'windows-x64' ? '.exe' : '';
    assert.equal(names.runner, 'teyra-wasm-run' + suffix);
    assert.equal(names.generator, 'teyra-wit-bindgen' + suffix);
    assert.equal(names.tools, 'teyra-wasm-tools' + suffix);
    assert.equal(names.host, suffix ? 'teyra_wasm_host.dll'
      : platform.startsWith('linux') ? 'libteyra_wasm_host.so' : 'libteyra_wasm_host.dylib');
    for (const file of [...Object.values(names), 'ignored.pdb']) await writeFile(path.join(kit, file), file, { mode: 0o644 });
    await writeFile(path.join(kit, noticeFile), notices);
    await stageWasm(platform, kit, bin);
    assert.deepEqual((await readdir(bin)).sort(), [...Object.values(names), noticeFile].sort());
    for (const file of Object.values(names)) {
      assert.equal(await readFile(path.join(bin, file), 'utf8'), file);
      if (process.platform !== 'win32') assert.equal((await stat(path.join(bin, file))).mode & 0o777, 0o755);
    }
    await assert.rejects(stageWasm(platform, kit, bin), { code: 'EEXIST' });
    const archive = path.join(root, process.platform === 'win32' ? 'test.zip' : 'test.tar.gz');
    archiveDistribution(root, archive);
    await verifyWasmArchive(platform, archive, bin);
    await writeFile(path.join(bin, names.runner), 'different');
    await assert.rejects(verifyWasmArchive(platform, archive, bin), /Changed Wasm companion/);
  }
});

test('the first cargo invocation can start without a registry or a home cache', async t => {
  const { root } = await workspace(t);
  const isolated = await cargoDirectory(root, undefined);
  assert.equal(isolated, path.join(root, 'cargo'));
  assert.ok((await stat(isolated)).isDirectory());
  const custom = path.join(root, 'nested', 'custom cargo');
  assert.equal(await cargoDirectory(root, custom), custom);
  await writeFile(path.join(custom, 'keep'), 'existing');
  await cargoDirectory(root, custom);
  assert.equal(await readFile(path.join(custom, 'keep'), 'utf8'), 'existing');
});

test('stop before unpacking an unexpected wasm-tools archive', async t => {
  const { root, kit } = await workspace(t);
  const bad = path.join(root, 'not-an-archive');
  await writeFile(bad, 'bad digest');
  await assert.rejects(source(kit, bad), /digest/);
  assert.deepEqual(await readdir(kit), ['tools.crate']);
});

test('reject empty files, links, local build paths and missing notices', async t => {
  const { root, kit, bin } = await workspace(t);
  const target = 'linux-x64';
  const names = wasmKit(target);
  const host = path.join(kit, names.host);
  await writeFile(host, '');
  await assert.rejects(stageWasm(target, kit, bin), /Invalid/);
  if (process.platform !== 'win32') {
    const outside = path.join(root, 'other');
    await writeFile(outside, 'other');
    await rm(host);
    await symlink(outside, host);
    await assert.rejects(stageWasm(target, kit, bin), /Invalid/);
    await rm(host);
  }
  await writeFile(host, '/Users' + '/sample/build');
  await assert.rejects(stageWasm(target, kit, bin), /Personal build path/);
  for (const file of Object.values(names)) await writeFile(path.join(kit, file), file);
  await writeFile(path.join(kit, noticeFile), 'incomplete');
  await assert.rejects(stageWasm(target, kit, bin), /Missing distribution notice/);
});
