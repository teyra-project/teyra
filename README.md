<p align="center">
  <img src=".github/assets/teyra.svg" width="88" height="88" alt="">
</p>

<h1 align="center">Teyra</h1>

<p align="center">
  A <b>general-purpose programming language</b> that compiles to native code.<br>
  Static typing, checked ownership and asynchronous I/O.
</p>

<p align="center">
  <a href="https://github.com/teyra-project/teyra/releases"><img src="https://img.shields.io/badge/Release%20Preview-0.106.0-8054CF" alt="Release Preview 0.106.0"></a>
  <a href="#install"><img src="https://img.shields.io/badge/CLI-macOS%20%7C%20Linux%20%7C%20Windows-8054CF" alt="CLI for macOS, Linux and Windows"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-8054CF" alt="MIT License"></a>
</p>

<p align="center">
  <a href="https://movpushmov.dev/teyra-language/en/"><b>Website</b></a> ·
  <a href="https://movpushmov.dev/teyra-language/en/book/"><b>Teyra Book</b></a> ·
  <a href="https://movpushmov.dev/teyra-language/en/sdk/" title="SDK guides">SDK</a> ·
  <a href="CONTRIBUTING.md">Contribute</a> ·
  <a href="CHANGELOG.md">What’s&nbsp;new</a>
</p>

<p align="center">
  <b>English</b> · <a href="README.ru.md">Русский</a>
</p>

<p align="center">
  <img src=".github/assets/orbit.svg" width="900"
       alt="A Teyra program derives launch status from the fuel level. Running teyra run prints Fueling, then Ready.">
</p>

<p align="center">
  <sub>At 40% fuel, the status is <code>Fueling</code>. Set the level to 100% and it becomes <code>Ready</code>.
  <a href="#quick-start">Run this example →</a></sub>
</p>

Teyra’s [compiler](compiler/) is written in Teyra. The same `teyra` command that runs a single
`.te` file can build the compiler from source.

## Contents

- [Highlights](#highlights)
- [Install](#install) — [macOS and Linux](#macos-and-linux) · [Windows](#windows)
- [Quick start](#quick-start)
- [Standard library](#standard-library) · [Developer tools](#developer-tools)
- [Build the compiler](#build-the-compiler) · [Tests](#tests)
- [Project structure](#project-structure)
- [Releases](#releases) · [License](#license)

## Highlights

**Ownership in the signature.** A function can borrow a value with `&T`, modify it through
`&mut T` or take ownership with `&move T`. The compiler checks how the caller uses the value
afterwards. [Learn about ownership](https://movpushmov.dev/teyra-language/en/book/ownership/)

**Systems programming.** Allocate blocks of memory in an arena and reset it to a
checkpoint to reuse the space. Call functions in native libraries with `import native fn`.

**Numerical computing and machine learning.** The [standard library](#standard-library)
can multiply matrices and solve linear systems. When training a model with stochastic
gradient descent, you can save both the weights and optimizer state and resume later.

**Reactive state outside the UI.** Derive a value with `store.map` and it stays in sync
with its source. The example above uses that in a terminal. A JSX component can read
the same state to display the result.

**JSX in ordinary `.te` files.** Write a component as a function, pass its inputs as
properties and nest children directly in the markup. The language server can take you
from a tag to its definition.

## Install

The installer adds `teyra` to your PATH. You’ll also need Clang and your platform’s native
toolchain to compile programs. [Installation guide](https://movpushmov.dev/teyra-language/en/book/getting-started/)

### macOS and Linux

```sh
curl -fsSL https://movpushmov.dev/teyra-language/install.sh | sh
```

### Windows

Run in PowerShell.

```powershell
irm https://movpushmov.dev/teyra-language/install.ps1 | iex
```

### Verify and update

Open a new terminal and run `teyra --version`. To update later, run `teyra self-update`.

## Quick start

Create a command-line project.

```sh
teyra create orbit --type cli
cd orbit
```

Replace `src/main.te` with the example from the illustration.

```te
import { print } from "std/io";
import { store } from "std/reactivity";

fn main() {
    const fuel = store(40);
    const status = fuel.map(level => level >= 80 ? "Ready" : "Fueling");
    print(status.get());
    const next = match fuel.set(100) {
        Ok(_) => status.get(),
        Err(reason) => reason
    };

    print(next);
}
```

From the directory containing `project.json`, start the program.

```sh
teyra run
```

You should see two lines.

```text
Fueling
Ready
```

Try changing `fuel.set(100)` to `fuel.set(70)`. Both lines now read `Fueling` because
the threshold is 80.

## Standard library

| Task | Package | Guide or example |
| --- | --- | --- |
| Manage memory with an arena | [`std/mem/arena`](std/mem/arena.te) | [Allocation and reset](tests/mem_arena_test.te) |
| Solve a system of linear equations | [`std/math/linalg`](std/math/linalg.te) | [Matrices and vectors](std/math/tests/math_linalg_test.te) |
| Group and join tables | [`std/data/dataframe`](std/data/dataframe.te) | [Data analysis](std/data/tests/data_dataframe_test.te) |
| Resume model training | [`std/ml/train`](std/ml/train.te) | [SGD and checkpoints](std/ml/tests/ml_train_test.te) |
| Manage entities in a game | [`std/game/ecs`](std/game/ecs.te) | [Components and queries](std/game/tests/game_ecs_test.te) |
| Derive state from other values | [`std/reactivity`](std/reactivity/) | [Stores and derived values](https://movpushmov.dev/teyra-language/en/sdk/std/reactivity/) |
| Compose and validate fields | [`std/forms`](std/forms/) | [Forms](https://movpushmov.dev/teyra-language/en/sdk/std/forms/) |
| Send an HTTP request | [`std/net`](std/net/) | [Fetch](https://movpushmov.dev/teyra-language/en/sdk/std/net/fetch/) |
| Read a JSON response | [`std/json`](std/json/) | [JSON](https://movpushmov.dev/teyra-language/en/sdk/std/json/) |
| Build a native interface | [`std/ui`](std/ui/) | [JSX](https://movpushmov.dev/teyra-language/en/sdk/std/ui/) · [Animation](https://movpushmov.dev/teyra-language/en/sdk/std/ui/animation/) |

Run the test examples from the repository root. The arena tests use `--memory-check`
to track allocations.

```sh
teyra test tests/mem_arena_test.te --memory-check
```

### Standard library paths

Starting with Preview 8, import submodules from their library. For example, use
[`std/app/docs`](std/app/docs.te) for HTTP documentation and
[`std/net/tcp/server`](std/net/tcp/server.te) for the TCP listener.
The compiler selects the provider for your target. When switching from
Preview 7, update any affected imports and re-exports, then run `teyra check`.

## Developer tools

[WebAssembly](WASM.md) covers core modules, multiple memories, WIT components and browser builds.
Preview 9 includes the WIT generator, validator, standalone runner and
[in-process runtime](runtime/wasm-host/README.md). Run a standalone export
with `teyra component run service.wasm --invoke 'greet("Ada")'`.
Use `teyra component provider-path` to locate the native library for an application.
The [native FFI guide](FFI.md) shows how to link a static archive and load a shared library at runtime.

| Command | What it does |
| --- | --- |
| `teyra check` | Check types and ownership without building an executable |
| `teyra fmt src/main.te` | Format a file in place |
| `teyra lint src/main.te` | Check a file for lint issues |
| `teyra test tests` | Run the project’s tests |
| `teyra run --dev` | Run a development build |
| `teyra build --prod` | Build an optimized executable |

The [VS Code extension](extensions/vscode/README.md) adds completion, inferred type hints,
diagnostics, formatting and go to definition for symbols, imports and JSX components.

### One terminal for desktop and mobile

With the compiler from `main`, run `teyra run --dev` in an app project with desktop or
mobile targets. The session starts the default target. Press **d** for the desktop,
**i** for a physical iPhone or iPad, **s** for the iOS simulator, **a** for Android
or **m** to choose a device with the arrow keys and Enter. Press **Shift+I**,
**Shift+S** or **Shift+A** to choose a device on a specific platform. You can add
multiple devices. Each target keeps its own hot reload state. Press **r** to
restart all active apps, **h** for shortcuts and active targets or
**q** to end the session. A manual restart resets in-memory app state.

```sh
teyra run --dev --target desktop,ios-device
teyra run --dev --target desktop,android --device emulator-5554
```

An explicit single target keeps the usual standalone launch. Mobile targets use
the app's platform projects and require the corresponding local SDK and signing setup.

### Offline SDK help

On builds with `teyra sdk --help`, search by task or symbol and pass the returned
reference to `inspect` or `examples`. The reference is bundled with the compiler.
No project, network access or JavaScript runtime is required.

```sh
teyra sdk search "virtual list"
teyra sdk inspect std/ui/kit/virtual
teyra sdk inspect 'std/ui/kit/virtual#VirtualList' --target ios --json
teyra sdk examples 'std/ui/kit/virtual#VirtualList' --limit 1
```

Use `--lang ru` for Russian and `--offset` to continue a page. For an MCP client,
configure `teyra sdk mcp --stdio` with the same executable. The server exposes three
read-only lookups. See [Teyra Skills](https://github.com/teyra-project/skills)
for examples of agent setup. Browse the [SDK site](https://movpushmov.dev/teyra-language/en/sdk/).

## Build the compiler

Start with Git, Node.js 24, curl, tar and a native Clang toolchain. The seed
script downloads a pinned Teyra release, checks the archive's SHA-256 and
extracts it into a new `.build/seed` directory. Your global installation stays
unchanged.

On macOS or Linux, run these commands in the repository root.

```sh
node tools/release/seed.mjs .build/seed
if [ "$(uname -s)" = Linux ]; then ulimit -s 65536; fi
mkdir -p build
TEYRA_STD_SOURCE_DIR="$PWD/std" .build/seed/bin/teyra build compiler/main.te --prod -o build/teyra
./build/teyra --version
```

Download the seed once. Use `--dev` for faster iteration.
The [contributor guide](CONTRIBUTING.md) covers Windows and offline builds.

### Tests

Run the conformance suite with the compiler you just built.

```sh
TEYRA="$PWD/build/teyra" tools/conformance_all.sh
```

## Project structure

| Path | Contents |
| --- | --- |
| [`compiler/`](compiler/) | Parser, type checker, ownership analysis and code generation |
| [`std/`](std/) | Standard library packages with their tests and probes |
| [`native/`](native/) · [`runtime/`](runtime/) | Platform integrations and runtime support |
| [`extensions/`](extensions/) | Editor integrations and language server |
| [`tests/`](tests/) · [`compiler/tests/`](compiler/tests/) | Test suites and compiler regressions |
| [`tools/`](tools/) | Build, release and conformance scripts |

An import of `std/text` resolves to [`std/text/index.te`](std/text/index.te).
Development manifests in [`std/overlays/`](std/overlays/) set `sourceRoot` to `..`
to load packages from this checkout.

## Releases

[Release previews](https://github.com/teyra-project/teyra/releases) include the compiler and SDK.
Preview updates can change source compatibility. Check the [changelog](CHANGELOG.md)
before upgrading.

## License

Teyra and its VS Code extension are available under the [MIT License](LICENSE).
The SDK ships with [third-party notices](THIRD_PARTY.md).

[Report a security issue privately](SECURITY.md)
