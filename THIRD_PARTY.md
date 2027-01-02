# Notices for Teyra distributions

Teyra's own compiler, SDK and editor extension use the [MIT license](LICENSE).
Keep the following notices with the corresponding files when redistributing a build.

- Text segmentation, normalization, case mapping and regular expressions use Unicode data.
  The [Unicode license](third_party/unicode/LICENSE.txt) also covers the tables embedded in the runtime.
- The HPACK Huffman table in `std/net/http2/hpack.te` comes from
  [RFC 7541, Appendix B](https://www.rfc-editor.org/rfc/rfc7541.html#appendix-B).
  See the [IETF notice](third_party/ietf/NOTICE.txt).
- MMKV is an optional native dependency. The standard CLI archive contains no MMKV binary.
  If you bundle it in your application, keep its [upstream notices](third_party/mmkv/LICENSE.TXT).
- The [optional in-process Wasm provider](runtime/wasm-host) uses
  [Wasmtime](https://github.com/bytecodealliance/wasmtime) and
  [wasm-tools](https://github.com/bytecodealliance/wasm-tools) crates.
  Its [lockfile](runtime/wasm-host/Cargo.lock) pins transitive dependencies.
  Preview 9 packages also contain a reduced build of the wasm-tools CLI,
  the WIT generator and the standalone component runner. Keep the bundled
  `WASM-NOTICES.txt` with these files. It lists the selected crates, versions
  and license texts for the target. The external WASI SDK, Wasmtime CLI, wac
  and jco are separate installations.

The source repository also includes independent conformance fixtures. Their
notices stay alongside the fixtures, including the gRPC compression data and
the license files inside the ThorVG test archives. These test inputs are
excluded from the installed SDK.
