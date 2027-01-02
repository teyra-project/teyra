import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync } from 'node:fs';
import { mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';
import { gunzipSync } from 'node:zlib';
import { archiveDistribution, stageNotices, stageStandard, verifyNotices, verifySdkCatalog, verifyWindowsStack } from './distribution.mjs';
import { checkBuildPaths } from './check-paths.mjs';
import { frames } from './lsp-smoke.mjs';
import { seedAsset, unpackSeed, version } from './seed.mjs';

async function workspace(t) {
  const dir = await mkdtemp(path.join(os.tmpdir(), 'teyra release test-'));
  t.after(() => rm(dir, { recursive: true, force: true }));
  return dir;
}

test('the Windows stack policy requires an x64 PE executable with a real reserve', async t => {
  const file = path.join(await workspace(t), 'tool.exe');
  const header = Buffer.alloc(512);
  const pe = 128;
  header.write('MZ');
  header.writeUInt32LE(pe, 0x3c);
  header.write('PE', pe);
  header.writeUInt16LE(0x8664, pe + 4);
  header.writeUInt16LE(240, pe + 20);
  header.writeUInt16LE(2, pe + 22);
  header.writeUInt16LE(0x20b, pe + 24);
  header.writeBigUInt64LE(8388608n, pe + 24 + 72);
  await writeFile(file, header);
  await verifyWindowsStack(file);
  await assert.rejects(verifyWindowsStack(file, 67108864), /stack reserve/);
  header.writeBigUInt64LE(1048576n, pe + 24 + 72);
  await writeFile(file, header);
  await assert.rejects(verifyWindowsStack(file), /stack reserve/);
  header.writeBigUInt64LE(67108864n, pe + 24 + 72);
  header.writeUInt16LE(0x2002, pe + 22);
  await writeFile(file, header);
  await assert.rejects(verifyWindowsStack(file), /Invalid Windows/);
  await writeFile(file, header.subarray(0, 96));
  await assert.rejects(verifyWindowsStack(file), /Invalid Windows/);
});

test('the SDK has one directory per library and a canonical source for each submodule', async () => {
  const root = new URL('../../', import.meta.url);
  const modules = JSON.parse(await readFile(new URL('tools/standard_exports.json', root), 'utf8'));
  const intrinsics = new Set(['std/io', 'std/memory', 'std/random']);
  const libraries = new Set();
  const sources = new Set();
  for (const { path: name } of modules) {
    assert.match(name, /^std\/[a-z][a-z0-9]*(?:\/|$)/, 'Put submodules and providers under their library: ' + name);
    if (intrinsics.has(name)) continue;
    libraries.add(name.split('/')[1]);
    const candidates = [name + '.te', name + '/index.te'].filter(file => existsSync(new URL(file, root)));
    assert.equal(candidates.length, 1, 'Expected one canonical source for ' + name);
    assert.ok(!sources.has(candidates[0]), 'Shared source path for ' + name);
    sources.add(candidates[0]);
  }
  for (const entry of await readdir(new URL('std/', root), { withFileTypes: true })) {
    if (entry.name.startsWith('.') || entry.name === 'overlays') continue;
    assert.ok(entry.isDirectory() && libraries.has(entry.name), 'Unexpected std entry: ' + entry.name);
  }
});

test('the seed has a fixed version and a separate SHA-256 for each release target', () => {
  assert.match(version, /^v\d+\.\d+\.\d+-preview\.[1-9]\d*$/);
  const hashes = new Set();
  for (const [platform, name, cpu] of [
    ['linux', 'linux', 'arm64'], ['linux', 'linux', 'x64'],
    ['darwin', 'macos', 'arm64'], ['darwin', 'macos', 'x64'], ['win32', 'windows', 'x64'],
  ]) {
    const { digests, url, filename } = seedAsset(platform, cpu);
    assert.equal(digests.length, 1);
    for (const digest of digests) {
      assert.match(digest, /^[a-f0-9]{64}$/);
      assert.ok(!hashes.has(digest));
      hashes.add(digest);
    }
    assert.equal(filename, `teyra-${name}-${cpu}.${platform === 'win32' ? 'zip' : 'tar.gz'}`);
    assert.equal(url, 'https://movpushmov.dev/teyra-language/releases/' + version + '/' + filename);
  }
  assert.equal(hashes.size, 5);
  assert.throws(() => seedAsset('linux', 'ia32'), /No bootstrap/);
});

test('damaged seed archives are rejected before extraction, including offline builds', async t => {
  const dir = await workspace(t);
  const archive = path.join(dir, 'corrupt.tar.gz');
  const out = path.join(dir, 'seed');
  await writeFile(archive, 'incomplete');
  await assert.rejects(unpackSeed(out, archive), /Checksum mismatch/);
  assert.equal(existsSync(out), false);
});

test('SDK help is pinned to exactly one matching manifest, even between previews of the same version', async t => {
  const dir = await workspace(t);
  const manifest = path.join(dir, '.teyra-standard-bundle.json');
  const catalog = path.join(dir, 'catalog_data.te');
  const source = '{"compilerVersion":"1.0.0","sourcesDigest":"a"}\n';
  const sha = createHash('sha256').update(source).digest('hex');
  const pin = 'export const SDK_MANIFEST = "' + sha + '";\n';
  await writeFile(manifest, source);
  await writeFile(catalog, '// SDK\n' + pin);
  await verifySdkCatalog(dir, catalog);
  await writeFile(manifest, source.replace('"a"', '"b"'));
  await assert.rejects(verifySdkCatalog(dir, catalog), /regenerate compiler\/sdk\/catalog_data/);
  await writeFile(manifest, source.trimEnd());
  await assert.rejects(verifySdkCatalog(dir, catalog), /standard bundle differ/);
  await writeFile(manifest, source);
  for (const bad of ['// ' + pin, pin + pin]) {
    await writeFile(catalog, bad);
    await assert.rejects(verifySdkCatalog(dir, catalog), /standard bundle differ/);
  }
});

test('only the exact source files listed in the standard bundle are packaged', async t => {
  const dir = await workspace(t);
  const module = { path: 'std/demo', source: 'demo/index.te',
    sha256: createHash('sha256').update('demo').digest('hex') };
  const manifest = modules => writeFile(path.join(dir, '.teyra-standard-bundle.json'),
    JSON.stringify({ kind: 'teyra-standard-bundle', version: 1, modules }));
  await mkdir(path.join(dir, 'demo'));
  await writeFile(path.join(dir, module.source), 'demo');
  await writeFile(path.join(dir, 'demo', 'test.te'), 'excluded');
  await manifest([module]);
  await stageStandard(dir, path.join(dir, 'valid'));
  assert.equal(await readFile(path.join(dir, 'valid', module.source), 'utf8'), 'demo');
  assert.equal(existsSync(path.join(dir, 'valid/demo/test.te')), false);
  await manifest([module, module]);
  await assert.rejects(stageStandard(dir, path.join(dir, 'duplicate')), /duplicate/);
  await manifest([{ ...module, source: '../other.te' }]);
  await assert.rejects(stageStandard(dir, path.join(dir, 'traversal')), /path/);
  await manifest([]);
  await assert.rejects(stageStandard(dir, path.join(dir, 'empty')), /empty/);
  await manifest([module]);
  await writeFile(path.join(dir, module.source), 'replaced');
  await assert.rejects(stageStandard(dir, path.join(dir, 'edited')), /does not match/);
});

test('clean builds keep native and Node temporary files inside the release workspace', {
  skip: !existsSync('.git') || (process.platform === 'win32' && process.env.RUNNER_OS !== 'Windows'),
}, () => {
  const check = `
    const { realpathSync } = require('node:fs');
    const assert = require('node:assert/strict');
    for (const dir of [require('node:os').tmpdir(), process.env.TEMP, process.env.TMP, process.env.TMPDIR]) {
      assert.equal(realpathSync(dir), realpathSync('.tmp'));
    }
  `;
  execFileSync('bash', ['tools/release/clean-source.sh', process.execPath, '-e', check]);
});

test('release archives preserve data without storing local owners or extended metadata', async t => {
  const dir = await workspace(t);
  const windows = process.platform === 'win32';
  const archive = path.join(dir, windows ? 'result.zip' : 'result.tar.gz');
  const bin = path.join(dir, 'bin');
  await mkdir(bin);
  const payload = Buffer.alloc(611, 65); // crosses a tar block boundary
  await writeFile(path.join(bin, 'sample'), payload);
  if (process.platform === 'darwin') {
    execFileSync('xattr', ['-w', 'org.teyra.release.test', 'private', path.join(bin, 'sample')]);
  }
  archiveDistribution(dir, archive);
  const tar = windows ? path.join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar';
  assert.deepEqual(execFileSync(tar, ['-xOf', archive, 'bin/sample']), payload);
  if (windows) return;

  const data = gunzipSync(await readFile(archive));
  const names = [];
  for (let pos = 0; data[pos];) {
    const text = (offset, size) => data.toString('ascii', pos + offset, pos + offset + size)
      .split('\0')[0].trim();
    names.push(text(0, 100));
    assert.equal(Number.parseInt(text(108, 8), 8), 0);
    assert.equal(Number.parseInt(text(116, 8), 8), 0);
    assert.ok(['', 'root'].includes(text(265, 32)));
    assert.ok(['', 'root'].includes(text(297, 32)));
    const size = Number.parseInt(text(124, 12), 8);
    assert.ok(Number.isSafeInteger(size));
    pos += 512 * (1 + Math.ceil(size / 512));
  }
  assert.deepEqual(names, ['bin/', 'bin/sample']);
});

test('the completed archive contains intact project and third-party notices', async t => {
  const dir = await workspace(t);
  await stageNotices(path.join(dir, 'bin'));
  const windows = process.platform === 'win32';
  const archive = path.join(dir, windows ? 'result.zip' : 'result.tar.gz');
  const pack = () => archiveDistribution(dir, archive);
  pack();
  await verifyNotices(archive);
  await writeFile(path.join(dir, 'bin/third_party/unicode/LICENSE.txt'), 'truncated');
  pack();
  await assert.rejects(verifyNotices(archive), /license notice/);
});

test('LSP framing handles split UTF-8 input, notifications and multiple replies per read', async () => {
  function frame(message) {
    const body = JSON.stringify(message);
    return Buffer.from(`Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`);
  }
  const messages = [{ method: 'diagnostic', params: 'проверка' }, { id: 1, result: {} }, { id: 2, result: null }];
  const data = Buffer.concat(messages.map(frame));
  const split = data.indexOf('проверка') + 1;
  const output = [];
  for await (const reply of frames([data.subarray(0, 2), data.subarray(2, split), data.subarray(split)])) {
    output.push(reply);
  }
  assert.deepEqual(output, messages);
  await assert.rejects(frames([data.subarray(0, split)]).next(), /Incomplete/);
  await assert.rejects(frames([Buffer.from('Content-Length: 9000000\r\n\r\n')]).next(), /Invalid/);
});

test('home paths in LLVM, native symbols and wide strings block publication', async t => {
  const dir = await workspace(t);
  const file = path.join(dir, 'compiler');
  const value = '/Users/example/work/project/main.te';
  const hex = Buffer.from(value).toString('hex');
  for (const bytes of [Buffer.from(value), Buffer.from(hex), Buffer.from(hex.toUpperCase()), Buffer.from(value, 'utf16le')]) {
    await writeFile(file, Buffer.concat([Buffer.alloc(1024 * 1024 - 3), bytes]));
    await assert.rejects(checkBuildPaths(file), error => {
      assert.match(error.message, /Personal build path in compiler \(user profile, (UTF-8|UTF-16LE|hex), byte 1048573\)/);
      assert.ok(!error.message.includes('example') && !error.message.includes(dir));
      return true;
    });
  }
  for (const encoding of ['utf8', 'utf16le']) {
    for (const base of ['Users', 'users']) {
      await writeFile(file, Buffer.from('C:\\' + base + '\\example\\AppData\\Local\\Temp\\teyra-package-test', encoding));
      await assert.rejects(checkBuildPaths(file), /Windows profile/);
    }
    await writeFile(file, Buffer.from('src/screens/home/view/screen.te', encoding));
    await checkBuildPaths(file);
    await writeFile(file, Buffer.from('module:22:/home/example/src/main.te', encoding));
    await assert.rejects(checkBuildPaths(file), /Personal build path/);
  }
  await writeFile(file, Buffer.from('src/screens/home/view').toString('hex'));
  await checkBuildPaths(file);
  await writeFile(file, Buffer.from('module:22:/home/example/main.te').toString('hex'));
  await assert.rejects(checkBuildPaths(file), /Personal build path/);
});
