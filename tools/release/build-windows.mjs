// The previous seed predates the Windows executable stack policy. Build the
// compiler with the same PE reserve as a release, even with that older seed.
// Scope MSVC's trailing linker options to this process and its children.
import { execFileSync } from 'node:child_process';
import { mkdir } from 'node:fs/promises';
import path from 'node:path';
import { verifyWindowsStack } from './distribution.mjs';

const [profile, ...extra] = process.argv.slice(2);
if (process.platform !== 'win32' || !['--dev', '--prod'].includes(profile) || extra.length) {
  throw new Error('Usage on Windows: node tools/release/build-windows.mjs --dev|--prod');
}
const reserve = 64 * 1024 * 1024;
const compiler = path.resolve('build/teyra.exe');
await mkdir(path.dirname(compiler), { recursive: true });
execFileSync(path.resolve('.build/seed/bin/teyra.exe'),
  ['build', 'compiler/main.te', profile, '-o', compiler], {
    env: { ...process.env, TEYRA_STD_SOURCE_DIR: path.resolve('std'), _LINK_: [process.env._LINK_, '/STACK:' + reserve].filter(Boolean).join(' ') },
    stdio: 'inherit',
  });
await verifyWindowsStack(compiler, reserve);
console.log('Checked Windows compiler stack reserve in the linked executable.');
