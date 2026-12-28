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

The source repository also includes independent conformance fixtures. Their
notices stay alongside the fixtures, including the gRPC compression data and
the license files inside the ThorVG test archives. These test inputs are
excluded from the installed SDK.
