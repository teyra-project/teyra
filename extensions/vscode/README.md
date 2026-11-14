# Veyra for VS Code

The local VSIX is version 0.4.0. It provides native language support for `.ve`, `.windows.ve`, `.linux.ve`, `.macos.ve`, `.ios.ve`, `.android.ve`, `.desktop.ve`, and `.mobile.ve` files, including JSX directly in ordinary `.ve` files without a `jsx!` wrapper, macro file, import, or filename suffix.

Features include:

- Syntax highlighting, nested comments, bracket matching, and snippets.
- Native JSX tag, component, and property definitions, plus lexical completion inside unfinished JSX.
- Compiler diagnostics for syntax, types, ownership, macros, and imports, including unsaved buffers.
- Hover, completion, go to definition, references, document highlights, prepare rename, and identity-checked rename edits.
- Signature help for checked callable identities and record constructors, with UTF-16 argument positions.
- Inlay hints for checked inferred types and semantic tokens with full, delta, and range requests.
- Document symbols and bounded workspace-symbol search across registered workspace roots.
- Token-preserving document and range formatting.
- Target platform selection from the status bar or **Veyra: Select Target Platform**.
- Read-only standard library and native SDK declarations opened by go to definition.

Rename and references rely on complete checked analysis and exact symbol identity. They return no edits or results for unresolved, ambiguous, conflicting, or incomplete cases. Workspace-symbol search is read-only and bounded: it visits `.ve` files under registered roots, with limits of 8 seconds, 128 source files, 500 results, and 4 MiB of source text. Symlinks and `.git`, `.veyra`, `vendor`, and `node_modules` trees are excluded; files that cannot be fully checked are omitted.

Install the local `.vsix` through **Extensions → … → Install from VSIX**. The `darwin-arm64` package includes a native Veyra language server for that host. Other desktop hosts need a matching `veyra-lsp` on `PATH` or an absolute `veyra.serverPath` setting. Build a server using the selfhost compiler:

```sh
bin/veyra build extensions/jsx/lsp.ve --release -o bin/veyra-lsp
```

The server is written in Veyra; JavaScript is only the VS Code client adapter. Language queries do not run the user's program, invoke Clang, or save buffers. Workspace executable overrides require a trusted workspace.

`@/` follows the compiler entry directory: the nearest ancestor containing `main.ve`, `lib.ve`, or a platform main file; otherwise it uses the open file's directory. Set `veyra.projectRoot` to the entry directory for custom entry names (absolute or relative to the workspace folder).

`veyra.target` selects one OS for `@cfg` and extensionless imports. Explicit `.ve` imports remain exact. All supported OS targets can be selected for analysis, but the packaged executable runs only on its host architecture. Mobile app hosts and native mobile UI adapters are separate work.

Diagnostics use the actual compiler, with UTF-16 editor positions and UTF-8 compiler spans. Analysis runs sequentially after a configurable 350 ms delay, so large projects may take time. The server retains parser caches and one active checked project; it does not yet have an incremental semantic dependency graph or preemptible checking. Generic bodies follow compiler specialization rules. Broken files retain parser-recovered declarations for lexical completion, while checked semantic features require valid complete analysis. Compiler intrinsics without a Veyra declaration have no source definition. Debug Adapter Protocol (DAP) support is not implemented.

Formatting uses the compiler's token-preserving formatter; unsupported or incomplete syntax returns no edits. JSX highlighting recognizes `jsx!(...)`; custom macro names continue to use ordinary Veyra highlighting.

Useful commands: **Veyra: Restart Language Server** and **Veyra: Show Language Server Output**. To trace communication, select **Trace** as the Veyra output log level, then set `veyra.trace.server` to `messages` or `verbose`.

This is a local experimental package and has not been published to the Marketplace.
