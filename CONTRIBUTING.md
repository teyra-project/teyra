# Contributing to Teyra

Start with a small program that demonstrates the behavior you want to change.
For a language proposal, include one example that should compile and one that
should fail. For security reports, use the [private reporting instructions](SECURITY.md).

## Build from a clean checkout

Use Git, Node.js 24, curl, tar and a native Clang toolchain. On macOS, install
the Xcode Command Line Tools. On Linux, install Clang and the C development
headers. On Windows x64, use LLVM and the Visual Studio C++ build tools with
the Windows SDK in a Developer PowerShell.

The compiler is written in Teyra. The [seed downloader](tools/release/seed.mjs)
fetches a specific public release, verifies its SHA-256 before extraction and
leaves your global installation alone. Run it once per checkout with a new
destination. For an offline build, pass the matching archive as a second
argument. The checksum is the same in both cases.

### macOS and Linux

```sh
node tools/release/seed.mjs .build/seed
if [ "$(uname -s)" = Linux ]; then ulimit -s 65536; fi
mkdir -p build
.build/seed/bin/teyra build compiler/main.te --dev -o build/teyra
./build/teyra --version
```

### Windows x64

```powershell
node tools/release/seed.mjs .build/seed
node tools/release/build-windows.mjs --dev
.\build\teyra.exe --version
```

The Windows helper gives the compiler the same 64 MiB virtual stack reserve
as the release build and verifies it in the executable. It leaves the
linker settings in your shell unchanged.

When a change introduces new syntax, the seed must still parse the source
files used to build the compiler and the release exporter. Exercise the new
syntax in tests compiled with the **new** compiler. To produce an optimized
binary, use `--prod` in place of `--dev`.

### Offline builds

Use the archive pinned by the checkout you are building. For example, on
an Apple Silicon Mac, the following command verifies a local copy of the
Preview 7 compiler for `main` before unpacking it.

```sh
node tools/release/seed.mjs .build/seed ./teyra-macos-arm64.tar.gz
```

The `v0.106.0-preview.7` tag itself builds with Preview 6. On macOS its
downloader accepts both published packagings of Preview 6. They contain
identical files and differ only in archive metadata. On `main` there is
one pinned Preview 7 checksum per target.

## Pick the checks that cover your change

From the repository root on macOS or Linux, start with the smallest relevant
test, then run the matching suite.

```sh
export TEYRA="$PWD/build/teyra"
"$TEYRA" test tests/array-iteration-test.te --memory-check --jobs 1
TEYRA="$TEYRA" tools/conformance_all.sh --jobs 2
```

- For parsing, typing, lowering or ownership, add positive and negative cases
  under [compiler/tests](compiler/tests/) or [tests](tests/). Check that the
  diagnostic points at the expression that caused the problem. Changes to
  code generation should pass the [two-generation build](tests/SELF_HOSTING.md).
- For an SDK change, test the public import and the behavior of the returned
  value. Include error and cleanup paths. Check target-specific code with
  `"$TEYRA" check path/to/file.te --target <triple>`. State separately which
  targets you ran on hardware.
- For editor changes, build the [language server](extensions/vscode/README.md)
  and run the extension tests against the newly built server.
- For the release pipeline, run `node --test tools/release/distribution.test.mjs`.
  The [release workflow](.github/workflows/release-preview.yml) builds native
  packages and tests the CLI, editor and installer.

## Organize SDK sources

Use a short lowercase library name at the root of `std/`. Keep submodules
and platform providers under the library. A module such as `std/net/tcp/server`
maps to [`std/net/tcp/server.te`](std/net/tcp/server.te). Its platform files
live in [`std/net/tcp/server/`](std/net/tcp/server/). Use one source per
import path, either `name.te` or `name/index.te`.

Register public exports and target masks in [the SDK catalog](tools/standard_exports.json).
After changing the catalog or its sources, regenerate tracked inputs in order.

```sh
"$TEYRA" run tools/generate_catalog.te
"$TEYRA" run tools/generate_platform_matrix.te
"$TEYRA" run tools/generate_create_mobile_hosts.te
"$TEYRA" run tools/generate_sources.te -- --standard
```

Rebuild the compiler and language server. Use the new compiler to run
`tools/generate_std_bundle.te` when working with an external SDK bundle.
For a renamed import, update the [migration table](compiler/standard/moves.te)
and run `node --test tools/tests/standard-imports.test.mjs` with `TEYRA`
pointing to the new compiler. The CLI skips hidden entries, symbolic links,
`bin`, `build`, `dist`, `node_modules`, `target`, `third_party` and `vendor`
during directory traversal. It parses the selected sources before replacing
files. Each replacement checks that the source still matches its original bytes.

## Before opening a pull request

Format the files you touched and keep generated output out of source changes
unless it is a tracked input. Run the repository checks from the checkout.

```sh
python3 tools/tests/markdown_links.py
"$TEYRA" run tools/hygiene_check.te -- --root "$PWD" --baseline tools/hygiene_baseline.json
```

Explain the behavior change, the tests you ran and any compatibility impact.
For a performance change, give the workload, hardware and before/after numbers.
Remove account names, private file paths, access tokens and signing material
from examples, screenshots and logs. Use a GitHub noreply email if you want
to keep your address private. Submit only code you have the right to contribute
under the [project license](LICENSE), and preserve [third-party notices](THIRD_PARTY.md).
