#!/usr/bin/env node
// Optional checkout-local Wasm tools. No shell, global installation or dependency fetch.
import { spawnSync } from 'node:child_process'
import { constants, copyFileSync, lstatSync, mkdirSync, readFileSync, rmdirSync, statSync, unlinkSync } from 'node:fs'
import { basename, dirname, isAbsolute, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = dirname(dirname(fileURLToPath(import.meta.url)))
const host = join(root, 'runtime', 'wasm-host')
const windows = process.platform === 'win32'
const exe = name => windows ? name + '.exe' : name
const library = { darwin: 'libteyra_wasm_host.dylib', linux: 'libteyra_wasm_host.so', win32: 'teyra_wasm_host.dll' }
const groups = {
  direct: ['node', 'teyra'],
  llvm: ['node', 'teyra', 'clang'],
  web: ['node', 'teyra', 'tools', 'jco', 'tsc'],
  component: ['node', 'teyra', 'tools', 'wasmtime', 'wac', 'jco', 'clang', 'sdk'],
  link: ['teyra', 'tools', 'wasmtime', 'sdk'],
  wide: ['node', 'teyra', 'tools', 'wasmtime', 'wac', 'clang'],
  runtime: ['teyra', 'tools', 'provider'],
  bindings: ['teyra', 'tools', 'provider', 'generator'],
  guest: ['node', 'teyra', 'tools', 'wasmtime', 'wac', 'jco', 'clang', 'provider', 'generator'],
  rust: ['rustc', 'cargo'],
}
const help = `node tools/wasm-toolkit.mjs build [--release] [--install NEW_DIRECTORY]
node tools/wasm-toolkit.mjs doctor [GROUP ...] [--release]
node tools/wasm-toolkit.mjs test [GROUP ...] [--release]

Groups: ${Object.keys(groups).join(', ')}, all (default)
Use test direct for a compiler-only check. See runtime/wasm-host/TOOLING.md.`

function fail(reason) { throw new Error(reason) }
function file(path) {
  if (!statSync(path, { throwIfNoEntry: false })?.isFile()) fail('missing file ' + path)
  return path
}
function execute(env, tool, args, live = false, input) {
  const result = spawnSync(tool, args, {
    cwd: root, env, input, encoding: 'utf8', windowsHide: true,
    ...(live ? { stdio: 'inherit' } : { timeout: 15000, maxBuffer: 4 * 1024 * 1024 }),
  })
  if (result.error) throw result.error
  const text = [result.stdout, result.stderr].filter(Boolean).join('\n').trim()
  if (result.status !== 0) fail(`${tool} ${args[0]} failed (${result.signal || result.status}) ${text.slice(0, 240)}`)
  return text
}
function binaries(dir) {
  if (!library[process.platform]) fail('the optional provider needs macOS, Linux or Windows')
  return {
    TEYRA_WIT_BINDGEN: join(dir, exe('teyra-wit-bindgen')),
    TEYRA_WASM_PROVIDER: join(dir, library[process.platform]),
    TEYRA_WASM_RUNNER: join(dir, exe('teyra-wasm-run')),
  }
}

export function environment(source, release) {
  const env = { ...source, CARGO_NET_OFFLINE: 'true', RUSTUP_AUTO_INSTALL: '0', npm_config_offline: 'true', NO_UPDATE_NOTIFIER: '1' }
  for (const key of ['CARGO_HOME', 'CARGO_TARGET_DIR', 'WASI_SDK_PATH', 'TEYRA_STD_BUNDLE', 'TEYRA_STD_SOURCE_DIR',
                     'TEYRA_WASM_TOOLKIT', 'TEYRA_WASM_PROVIDER']) {
    if (env[key]) env[key] = resolve(env[key])
  }
  for (const key of ['TEYRA', 'WASM_TOOLS', 'TEYRA_WASMTIME', 'TEYRA_WAC', 'TEYRA_JCO', 'TEYRA_TSC', 'TEYRA_NODE',
                     'TEYRA_WIT_BINDGEN', 'TEYRA_WASM_RUNNER', 'TEYRA_CLANG', 'CARGO', 'RUSTC']) {
    if (/[\\/]/.test(env[key] || '')) env[key] = resolve(env[key])
  }
  for (const key of ['TEYRA_JCO', 'TEYRA_TSC']) {
    if (/\.[cm]?js$/.test(env[key])) env[key] = resolve(env[key])
  }
  if (!env.TEYRA_TSC && env.TEYRA_JCO && isAbsolute(env.TEYRA_JCO)) {
    const dir = dirname(env.TEYRA_JCO)
    const modules = basename(dir) === '.bin' ? dirname(dir) : resolve(dir, '../../..')
    if (basename(modules) === 'node_modules' &&
        (basename(dir) === '.bin' || dir === join(modules, '@bytecodealliance', 'jco', 'dist'))) {
      const local = join(modules, 'typescript', 'lib', 'tsc.js')
      if (statSync(local, { throwIfNoEntry: false })?.isFile()) env.TEYRA_TSC = local
    }
  }
  env.CARGO_TARGET_DIR ||= env.CARGO_BUILD_TARGET_DIR ? resolve(env.CARGO_BUILD_TARGET_DIR) : join(host, 'target')
  env.TEYRA_NODE ||= process.execPath
  env.TEYRA ||= 'teyra'
  delete env.TEST_WASM_BACKEND
  const output = join(env.CARGO_TARGET_DIR, env.CARGO_BUILD_TARGET || '', release ? 'release' : 'debug')
  const dir = env.TEYRA_WASM_TOOLKIT || output
  if (library[process.platform]) {
    const defaults = binaries(dir)
    env.TEYRA_WIT_BINDGEN ||= defaults.TEYRA_WIT_BINDGEN
    if (statSync(defaults.TEYRA_WASM_RUNNER, { throwIfNoEntry: false })?.isFile()) {
      env.TEYRA_WASM_RUNNER ||= defaults.TEYRA_WASM_RUNNER
    }
    if (env.TEYRA_WASM_TOOLKIT || statSync(defaults.TEYRA_WASM_PROVIDER, { throwIfNoEntry: false })) {
      env.TEYRA_WASM_PROVIDER ||= defaults.TEYRA_WASM_PROVIDER
    }
  }
  const clang = env.TEYRA_CLANG || (env.WASI_SDK_PATH ? join(env.WASI_SDK_PATH, 'bin', exe('clang')) : 'clang')
  delete env.TEYRA_CLANG
  return { env, output, clang }
}

function check(selected, { env, clang, output }) {
  const needed = new Set(selected.flatMap(group => groups[group]))
  if (env.WASM_TOOLS && (selected.includes('direct') || selected.includes('llvm'))) needed.add('tools')
  if (env.TEYRA_WASM_PROVIDER && selected.some(g => g === 'component' || g === 'link')) needed.add('provider')
  const inspect = (tool, ...args) => execute(env, tool, args)
  function version(tool, ...prefix) {
    const first = inspect(tool, ...prefix, '--version').split('\n')[0]
    if (!/\d+\.\d+/.test(first)) fail('cannot identify version of ' + tool)
    return first
  }
  function features(text, ...names) {
    for (const flag of names) if (!text.includes(flag)) fail('missing support for ' + flag)
  }
  const probes = {
    node() {
      // (module (memory 0) (memory 0))
      if (!WebAssembly.validate(Buffer.from('0061736d0100000005050200000000', 'hex'))) fail('Node needs multi-memory')
      if (selected.includes('web') && (typeof WebAssembly.Suspending !== 'function' ||
          typeof WebAssembly.promising !== 'function')) fail('the full web tests need Node with WebAssembly JSPI')
      return process.version
    },
    teyra() {
      const info = version(env.TEYRA)
      const flags = inspect(env.TEYRA, '--help')
      features(flags, '--wasm-backend', '--wasm-memory')
      if (selected.includes('llvm')) features(flags, '--wasm-opt')
      if (needed.has('generator') || needed.has('wasmtime') || selected.includes('web')) {
        const commands = inspect(env.TEYRA, 'component', '--help')
        if (needed.has('generator')) features(commands, 'bindings', '--guest')
        if (selected.includes('component')) features(commands, 'shared', 'web')
        if (selected.includes('web')) features(commands, 'web', '--sync', '--multi-memory', '--async-import', '--async-export')
        if (selected.includes('link')) features(commands, '--stack-size')
      }
      return info
    },
    tools() {
      const tool = env.WASM_TOOLS || 'wasm-tools'
      const info = version(tool)
      if (needed.has('wasmtime') || selected.includes('web')) execute(env, tool, ['validate', '--features',
        'cm-async,cm-error-context,cm-map,cm-fixed-length-lists', '-'], false, Buffer.from('0061736d0d000100', 'hex'))
      return info
    },
    wasmtime() {
      const tool = env.TEYRA_WASMTIME || 'wasmtime'
      const info = version(tool)
      features(inspect(tool, 'run', '-W', 'help'), 'multi-memory', 'component-model-async', 'component-model-map',
        'component-model-error-context', 'component-model-fixed-length-lists')
      features(inspect(tool, 'run', '-S', 'help'), 'p3')
      return info
    },
    wac() {
      const tool = env.TEYRA_WAC || 'wac'
      const info = version(tool)
      features(inspect(tool, '--help'), 'plug', 'compose')
      return info
    },
    jco() {
      const tool = env.TEYRA_JCO || 'jco'
      const cmd = /\.[cm]?js$/.test(tool) ? [env.TEYRA_NODE, tool] : [tool]
      const info = version(...cmd)
      const flags = inspect(...cmd, 'transpile', '--help')
      features(flags, '--instantiation', '--no-wasi-shim', '--no-nodejs-compat', '--multi-memory')
      if (selected.includes('web')) features(flags, '--async-mode', 'jspi', '--async-imports', '--async-exports')
      return info
    },
    tsc() {
      const tool = env.TEYRA_TSC || 'tsc'
      return /\.[cm]?js$/.test(tool) ? version(process.execPath, tool) : version(tool)
    },
    clang() {
      const info = version(clang)
      features(inspect(clang, '--print-targets'), 'wasm32')
      return info
    },
    sdk() {
      if (!env.WASI_SDK_PATH) fail('set WASI_SDK_PATH to the WASI SDK root')
      for (const name of ['clang', 'wasm-ld']) file(join(env.WASI_SDK_PATH, 'bin', exe(name)))
      file(join(env.WASI_SDK_PATH, 'share', 'wasi-sysroot', 'lib', 'wasm32-wasip1', 'libc.a'))
      file(inspect(join(env.WASI_SDK_PATH, 'bin', exe('clang')), '--no-default-config',
        '--target=wasm32-wasip1', '--print-libgcc-file-name'))
      return env.WASI_SDK_PATH
    },
    provider() {
      return file(env.TEYRA_WASM_PROVIDER || binaries(env.TEYRA_WASM_TOOLKIT || output).TEYRA_WASM_PROVIDER)
    },
    generator() {
      const source = inspect(env.TEYRA_WIT_BINDGEN, join(host, 'tests', 'all-types.wit'), '--guest', './impl')
      features(source, '// @teyra-wit-guest v1 utf16')
      return 'guest v1 UTF-16 · ' + env.TEYRA_WIT_BINDGEN
    },
    cargo: () => version(env.CARGO || 'cargo'),
    rustc() {
      const info = version(env.RUSTC || 'rustc')
      const required = readFileSync(join(host, 'Cargo.toml'), 'utf8').match(/^rust-version = "([\d.]+)"/m)[1]
      const [major, minor] = info.match(/\d+\.\d+/)[0].split('.').map(Number)
      const [a, b] = required.split('.').map(Number)
      if (major < a || (major === a && minor < b)) fail('need Rust ' + required + ' or newer, found ' + info)
      return info
    },
  }
  let failed = 0
  for (const name of needed) {
    try { console.log('  ok  ' + name.padEnd(10) + probes[name]()) }
    catch (error) { failed++; console.error('  !!  ' + name.padEnd(10) + error.message) }
  }
  if (failed) {
    const reason = failed === 1 ? '1 unavailable dependency' : `${failed} unavailable dependencies`
    fail(reason + '. See runtime/wasm-host/TOOLING.md')
  }
}

export function install(files, destination) {
  for (const path of Object.values(files)) file(path)
  mkdirSync(destination, { mode: 0o700 })
  const created = []
  try {
    for (const path of Object.values(files)) {
      const target = join(destination, basename(path))
      copyFileSync(path, target, constants.COPYFILE_EXCL)
      created.push(target)
    }
  } catch (error) {
    for (const target of created) unlinkSync(target)
    rmdirSync(destination)
    throw error
  }
}

export function suites(group, { env, clang }) {
  const child = { ...env }
  if (groups[group].includes('clang')) child.TEYRA_CLANG = clang
  if (group === 'direct' || group === 'llvm') child.TEST_WASM_BACKEND = group
  const names = child.TEST_WASM_BACKEND
    ? ['direct', 'memory', 'memory-check', 'arithmetic', 'collections', 'direct-tasks', 'async-control', 'globals', 'reactivity']
    : group === 'guest' ? ['guest', 'wait'] : [group]
  if (group === 'llvm') names.push('llvm-wide')
  return { child, files: names.map(name => join(root, 'tools', 'tests', 'wasm-' + name + '.test.mjs')) }
}

function main([command, ...args]) {
  if (!command || ['--help', '-h', 'help'].includes(command)) return console.log(help)
  if (!['build', 'doctor', 'test'].includes(command)) fail(help)
  const release = args.includes('--release')
  if (release) args.splice(args.indexOf('--release'), 1)
  let destination
  if (command === 'build' && args.length === 2 && args[0] === '--install' && args[1] && !args[1].startsWith('-')) {
    destination = resolve(args[1])
    if (lstatSync(destination, { throwIfNoEntry: false })) fail('choose a new install directory')
    args = []
  }
  if (command === 'build' && args.length) fail(help)
  const config = environment(process.env, release)
  const { env, output } = config
  const cargo = action => execute(env, env.CARGO || 'cargo', [action, '--locked', '--offline',
    '--manifest-path', join(host, 'Cargo.toml'), '--lib', ...(action === 'build' ? ['--bin', 'teyra-wit-bindgen', '--bin', 'teyra-wasm-run'] : []),
    ...(release ? ['--release'] : [])], true)
  if (command === 'build') {
    check(['rust'], config)
    const files = binaries(output)
    cargo('build')
    for (const path of Object.values(files)) file(path)
    if (destination) install(files, destination)
    console.log(JSON.stringify(binaries(destination || output), null, 2))
    return
  }
  const selected = !args.length || (args.length === 1 && args[0] === 'all') ? Object.keys(groups) : [...new Set(args)]
  if (selected.some(name => !Object.hasOwn(groups, name))) fail(help)
  check(selected, config)
  if (command === 'doctor') return
  for (const group of selected) {
    console.log('\nTesting ' + group)
    if (group === 'rust') cargo('test')
    else {
      const { child, files } = suites(group, config)
      // Some backend suites include unconditional direct-only cases. Run them once.
      const filter = group === 'llvm' ? ['--test-name-pattern=^llvm '] : []
      execute(child, process.execPath, ['--test', '--test-concurrency=1', ...filter, ...files], true)
    }
  }
}

if (import.meta.main ?? (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url))) {
  try { main(process.argv.slice(2)) }
  catch (error) { console.error(error.message); process.exitCode = 1 }
}
