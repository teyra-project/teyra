# Local WebAssembly toolkit

Run the commands below from the Teyra checkout that matches your compiler and SDK.
The [WebAssembly guide](../../WASM.md) describes the language and CLI. The
[host guide](README.md) covers the embedded API.

Preview 9 archives include the host library, WIT generator, standalone runner
and a private copy of wasm-tools. A direct core build needs only the compiler.
Use `teyra component provider-path` to locate the host for an installed CLI.
The [toolkit helper](../../tools/wasm-toolkit.mjs) uses Node's standard library.
It does not run the Teyra installer, change your shell profile or fetch packages.
Use trusted local executables. The helper does not sandbox them.

## Start with one capability

```sh
node tools/wasm-toolkit.mjs doctor direct
node tools/wasm-toolkit.mjs test direct
```

The first command checks what your compiler actually advertises and whether Node
can validate two Wasm memories. If it reports a missing flag, point `TEYRA` at a
matching compiler. Set `TEYRA_STD_BUNDLE` only when using a separate SDK bundle.

## Build the native tools from source

Install a native Rust toolchain meeting the `rust-version` in
[Cargo.toml](Cargo.toml). The local Cargo cache or a configured vendor directory
must already contain the packages in [Cargo.lock](Cargo.lock). Both build and
test use `--locked --offline`. An incomplete cache is an error. If another
developer supplies these binaries, skip compilation and set
`TEYRA_WASM_TOOLKIT` to the trusted directory containing them.

```sh
node tools/wasm-toolkit.mjs doctor rust
node tools/wasm-toolkit.mjs build
node tools/wasm-toolkit.mjs test rust
```

The default output is `runtime/wasm-host/target/debug`. Use `--release`
on build and subsequent commands for optimized binaries. Pass `--install`
to copy the library, generator and runner to another local directory. The parent must
exist and the destination must be new. The native library must match the
architecture and OS of the application process.

### macOS and Linux

```sh
mkdir -p .build
node tools/wasm-toolkit.mjs build --install .build/wasm-kit
export TEYRA_WASM_TOOLKIT="$PWD/.build/wasm-kit"
export TEYRA_WIT_BINDGEN="$TEYRA_WASM_TOOLKIT/teyra-wit-bindgen"
export TEYRA_WASM_RUNNER="$TEYRA_WASM_TOOLKIT/teyra-wasm-run"
case "$(uname -s)" in
  Darwin) export TEYRA_WASM_PROVIDER="$TEYRA_WASM_TOOLKIT/libteyra_wasm_host.dylib" ;;
  Linux)  export TEYRA_WASM_PROVIDER="$TEYRA_WASM_TOOLKIT/libteyra_wasm_host.so" ;;
esac
node tools/wasm-toolkit.mjs test runtime bindings
```

### Windows PowerShell

```powershell
New-Item -ItemType Directory -Force .build | Out-Null
node tools/wasm-toolkit.mjs build --install .build/wasm-kit
$env:TEYRA_WASM_TOOLKIT = (Resolve-Path .build/wasm-kit).Path
$env:TEYRA_WIT_BINDGEN = Join-Path $env:TEYRA_WASM_TOOLKIT 'teyra-wit-bindgen.exe'
$env:TEYRA_WASM_RUNNER = Join-Path $env:TEYRA_WASM_TOOLKIT 'teyra-wasm-run.exe'
$env:TEYRA_WASM_PROVIDER = Join-Path $env:TEYRA_WASM_TOOLKIT 'teyra_wasm_host.dll'
node tools/wasm-toolkit.mjs test runtime bindings
```

Only the helper reads `TEYRA_WASM_TOOLKIT`. Individual overrides take priority.
When switching compiler revisions, rebuild the tools and point the settings
at the new installation. Older copies can expose a different set of operations.
The CLI reads `TEYRA_WIT_BINDGEN`. An application explicitly passes the trusted
absolute provider path to `openWasmHost`. A minimal end-to-end check is to run

```sh
teyra component bindings runtime/wasm-host/tests/all-types.wit --guest ./main
```

This prints an adapter beginning with `// @teyra-wit-guest v1 utf16`. The
`runtime` group verifies the library by loading it into a real Teyra application.

## Select integration tests

`doctor` and `test` accept one or more group names. Omitting names selects
`all`, including Rust. Dependencies are checked before running any group. The
test runner executes groups sequentially in temporary directories. The provider
probe checks that a file exists. Only integration tests load the provider.
The runtime test covers native hosting on Windows too. Its extra POSIX mod
example runs on macOS and Linux.

| Group | What runs | Additional tools |
| --- | --- | --- |
| `direct` | Scalar control flow, checked arithmetic and multi-memory without LLVM | Node with multi-memory and Teyra |
| `llvm` | Checked 64-bit arithmetic at `--wasm-opt 0`, `1`, `2`, `3`, `s`, `z`, scalar execution and multi-memory | Clang with a wasm32 target and linker |
| `wide` | Scalar WIT signatures across the 16-argument boundary on both backends | Clang, wasm-tools, wasmtime and wac |
| `web` | Browser ESM bindings, delayed JavaScript imports and TypeScript declarations | Node with JSPI, wasm-tools, jco and tsc |
| `component` | WIT checks, WAC, guest libraries, WASI profiles and browser ESM in Node | WASI SDK, wasm-tools, wasmtime, wac and jco. A configured provider also exercises embedded linking. |
| `link` | PIC import checks, guest aliases, stack limits and `dlopen` | WASI SDK, wasm-tools and wasmtime. Set a provider for the in-process path. |
| `runtime` | Native host, linked instances and async calls | Native compiler, provider and wasm-tools |
| `bindings` | Host code generation and calls with resources and streams | Runtime dependencies and WIT generator |
| `guest` | Guest adapter, generated host, composition, suspended transfers and browser ESM | Host and generator, WASI SDK Clang, wasm-tools, wasmtime, wac and jco |
| `rust` | Provider library unit tests | Local Rust, Cargo and cached dependencies |

```sh
node tools/wasm-toolkit.mjs doctor component guest
node tools/wasm-toolkit.mjs test direct llvm
node tools/wasm-toolkit.mjs test web
node tools/wasm-toolkit.mjs test component link guest
node tools/wasm-toolkit.mjs test all
```

## Tool paths

Override individual programs with executable paths, without command-line flags.
Relative paths are resolved before entering test directories. No `npx` step is
needed. The following versions identify one development setup. Feature probes,
the Rust manifest and the actual integration tests determine compatibility.

| Variable | Local tool | Example version |
| --- | --- | --- |
| `TEYRA` | Teyra with `component bindings --guest` | Check the command help as well as the version |
| `WASM_TOOLS` | `wasm-tools` | 1.264.0 |
| `TEYRA_WASM_RUNNER` | `teyra-wasm-run` for standalone WAVE calls | Same revision as Teyra |
| `TEYRA_WASMTIME` | `wasmtime` for WASI commands and explicit overrides | 52.0.1 |
| `TEYRA_WAC` | `wac` | 0.12.1 |
| `TEYRA_JCO` | `jco` or its JS entry point | 1.44.0 |
| `TEYRA_TSC` | TypeScript compiler or its JS entry point for `web` | 7.0.2 |
| `TEYRA_NODE` | Node for the jco JS entry point | 26.13.1 |
| `WASI_SDK_PATH` | WASI SDK root with `bin` and `share/wasi-sysroot` | 35 |
| `TEYRA_CLANG` | Explicit Wasm Clang, preferred over the SDK path | 23.1.6 |
| `RUSTC`, `CARGO` | Native Rust tools | 1.100.1 |

For a local jco package on Windows, point `TEYRA_JCO` to the JavaScript file
listed in the package's `bin.jco` entry, such as
`node_modules/@bytecodealliance/jco/dist/jco.js`. Teyra runs `.js`, `.mjs` and
`.cjs` entries with Node directly. Shell launchers such as `jco.cmd` are unnecessary.

The `web` tests run offline in Node. They do not launch a browser. JSPI is a
requirement for the delayed import tests. Ordinary browser packages built
without the asynchronous selectors do not require JSPI. Set `TEYRA_TSC`
to your TypeScript executable or `node_modules/typescript/lib/tsc.js`. If omitted,
the helper looks beside a local `TEYRA_JCO` installation in `node_modules` before
trying `tsc` on the search path.

Use `CARGO_HOME` for an existing dependency cache, `CARGO_TARGET_DIR` for build
products and `CARGO_BUILD_JOBS` for build parallelism. Keep `TEYRA_CLANG` scoped
to Wasm when running commands manually. The helper separates the Wasm compiler
from native host compilation in its test groups.
