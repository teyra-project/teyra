# Teyra for VS Code

The local VSIX provides native language support for `.te`, `.windows.te`, `.linux.te`, `.macos.te`, `.ios.te`, `.android.te`, `.desktop.te`, and `.mobile.te` files, including JSX directly in ordinary `.te` files without a `jsx!` wrapper, macro file, import, or filename suffix.

Features include:

- Syntax highlighting, nested comments, bracket matching, and snippets.
- Native JSX tag, component, and property definitions, plus lexical completion inside unfinished JSX.
- Compiler diagnostics for syntax, types, ownership, macros, and imports, including unsaved buffers.
- Hover, completion, go to definition, references, document highlights, prepare rename, and identity-checked rename edits.
- Suggestions while typing language syntax, JSX, module paths and imported names. Import suggestions work inside unfinished paths.
- Inlay type hints for inferred types where an annotation is omitted.
- Cmd/Ctrl+Click opens an import path at the module selected for the current target.
- Signature help for checked callable identities and record constructors, with UTF-16 argument positions.
- Inlay hints for checked inferred types and semantic tokens with full, delta, and range requests.
- Document symbols and bounded workspace-symbol search across registered workspace roots.
- Token-preserving document and range formatting.
- Target platform selection from the status bar or **Teyra: Select Target Platform**.
- Read-only standard library and native SDK declarations opened by go to definition.

Rename and references rely on complete checked analysis and exact symbol identity. They return no edits or results for unresolved, ambiguous, conflicting, or incomplete cases. Workspace-symbol search is read-only and bounded: it visits `.te` files under registered roots, with limits of 8 seconds, 128 source files, 500 results, and 4 MiB of source text. Symlinks and `.git`, `.teyra`, `vendor`, and `node_modules` trees are excluded; files that cannot be fully checked are omitted.

Install the local `.vsix` through **Extensions → … → Install from VSIX**. The `darwin-arm64` package includes a native Teyra language server for that host. Other desktop hosts need a matching `teyra-lsp` on `PATH` or an absolute `teyra.serverPath` setting. Use the self-hosted compiler for an optimized server build.

```sh
build/teyra build extensions/jsx/lsp.te --prod -o build/teyra-lsp
```

On Apple Silicon, the full LLVM toolchain packaged beside the compiler also supports
profile-guided optimization. Run `python3 tools/build_profiled_lsp.py build/teyra build/lsp`
from the repository root with a fresh output directory. The script generates its own
project for profiling and verifies both the stack reports and the signed binary.
Set `teyra.serverPath` to the absolute path of `build/lsp/teyra-lsp`. The matching
`std` bundle is included in the output directory.

Run `npm ci` and `npm run package` in `extensions/vscode` to create a VSIX.
The packager stages a copy of each bundled server, removes macOS debug paths
on a Mac and checks the resulting executables for local build paths.
The development binaries and their debug symbols stay in place.

The server is written in Teyra. JavaScript handles the VS Code client and packaging. Language queries do not run the user's program, invoke Clang, or save buffers. Workspace executable overrides require a trusted workspace.

`@/` follows the compiler entry directory: the nearest ancestor containing `main.te`, `lib.te`, or a platform main file; otherwise it uses the open file's directory. Set `teyra.projectRoot` to the entry directory for custom entry names (absolute or relative to the workspace folder).

With `teyra.target` set to `auto`, Teyra uses a document’s platform suffix or directory, or an unambiguous active native SDK import. A shared `.mobile.te` file uses a mobile target, with iOS as the fallback on macOS and Android on Windows and Linux. Other documents use the host as fallback. The legacy `host` setting also selects automatic detection. Select an OS to use a fixed target for `@cfg`, module resolution, completion and diagnostics. A target declared by a project profile still applies. Explicit `.te` imports continue to select the exact file.

Diagnostics use the compiler, with UTF-16 editor positions and UTF-8 compiler spans. The `teyra.debounceMs` setting defaults to 90 ms. On large projects the server prioritizes the edited file, then checks affected open tabs and remaining dependencies. A pending check never clears diagnostics for an unchecked tab. Hover and go to definition use the current declaration index while the checked index is being built, including when an unrelated import is broken. Unambiguous callback parameters can use local declarations, imported receiver types and array elements before project diagnostics finish. Ambiguous calls and more complex inference use checked analysis. Generic bodies follow compiler specialization rules. Broken files retain parser-recovered declarations for lexical completion. Compiler intrinsics without a Teyra declaration have no source definition. Debug Adapter Protocol (DAP) support is not implemented.

Formatting uses the compiler's token-preserving formatter; unsupported or incomplete syntax returns no edits. JSX highlighting recognizes `jsx!(...)`; custom macro names continue to use ordinary Teyra highlighting.

Useful commands: **Teyra: Restart Language Server** and **Teyra: Show Language Server Output**. To trace communication, select **Trace** as the Teyra output log level, then set `teyra.trace.server` to `messages` or `verbose`.

This is a local experimental package and has not been published to the Marketplace.

Run the editor integration suite from the repository root with the built server and a local VS Code executable. The suite opens a separate VS Code profile and writes its report under `logs/`.

```sh
TEYRA_LSP_SERVER="$PWD/build/teyra-lsp" \
VSCODE_TEST_EXECUTABLE="/Applications/Visual Studio Code.app/Contents/MacOS/Code" \
npm --prefix extensions/vscode run test:host
```
