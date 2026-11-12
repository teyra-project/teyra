# Veyra for VS Code

Version 0.3.0 adds typed `native/<os>/<package>` SDK imports with hover, member completion, target diagnostics and read-only `veyra-sdk:` definitions.

Native JSX `<Component />` in ordinary `.ve` files: no `jsx!`, macro file, import or filename suffix is required.

Native language support for `.ve`, including `.windows.ve`, `.linux.ve`, `.macos.ve`, `.ios.ve`, `.android.ve`, `.desktop.ve` and `.mobile.ve`.

- Syntax highlighting, nested comments, native JSX with nested tags/generics, bracket matching and snippets.
- Component/tag/property definitions and lexical completion inside unfinished JSX.
- Compiler diagnostics for syntax, types, ownership, macros and imports in unsaved buffers.
- Hover, completion, go to definition, document/project symbols and safe formatting.
- Target platform selection from the status bar or **Veyra: Select Target Platform**.
- Read-only standard library sources opened by go to definition.

Install the local `.vsix` through **Extensions → … → Install from VSIX**. The `darwin-arm64` package includes a native server built from Veyra. Other desktop hosts need a matching `veyra-lsp` on PATH or an absolute `veyra.serverPath` setting. Build it using the selfhost compiler:

```sh
bin/veyra build extensions/jsx/lsp.ve --release -o bin/veyra-lsp
```

The server is Veyra; JavaScript is only the VS Code client adapter. No Rust bootstrap or Python process is used. Language queries do not run the user's program, invoke Clang or save buffers. Workspace executable overrides are disabled until the workspace is trusted.

`@/` follows the compiler entry directory: the nearest ancestor containing `main.ve`, `lib.ve` or a platform main file, otherwise the open file directory. Set `veyra.projectRoot` to the entry directory for custom entry names (absolute or relative to the workspace folder).

`veyra.target` selects one OS for `@cfg` and extensionless imports. Explicit `.ve` imports remain exact. All five target OSes can be selected; the packaged executable runs only on its host architecture. Mobile app hosts and native mobile UI adapters are separate work.

Diagnostics use the actual compiler, with UTF-16 editor positions and UTF-8 compiler spans. Analysis runs sequentially after a configurable 350 ms delay, so large projects may take time. The native server retains parser caches and one active checked project; it does not yet have an incremental semantic dependency graph or preemptible checking. Generic bodies follow the compiler's specialization rules. Broken files keep the declarations recovered by the editor parser. Workspace symbols cover the active document's imported project, rather than scanning unrelated files. Compiler intrinsics without a Veyra declaration have no source definition. Rename, references, signature help, semantic tokens and DAP are not advertised.

Formatting uses the compiler's token-preserving formatter; unsupported/incomplete syntax returns no edits. JSX highlighting recognizes `jsx!(...)`; custom macro names continue to use ordinary Veyra highlighting.

Useful commands: **Veyra: Restart Language Server**, **Veyra: Show Language Server Output**. To debug communication, select **Trace** as the Veyra output log level, then set `veyra.trace.server` to `messages` or `verbose`.

This is a local experimental package. It has not been published to Marketplace.
