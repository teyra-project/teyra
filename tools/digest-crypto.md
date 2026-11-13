# Source manifest digest fast path

`tools/support.digest` uses the current `shasum -a 256` implementation as its
portable fallback. On macOS only, it first opens the path without shell
quoting, uses `lseek` to check size, and hashes regular seekable inputs of at
most 1 MiB with CommonCrypto's one-shot `CC_SHA256` call. It reads no bytes
for files larger than that limit. Unsupported paths, failed system calls,
growth/shrink during the bounded read, and non-macOS targets use the existing
`shasum` fallback. The caller still receives the same lowercase 64-digit
digest, or an empty string when both paths cannot hash the file.

The ABI was checked against the installed macOS 26.5 SDK:
`CommonCrypto/CommonDigest.h` declares
`unsigned char *CC_SHA256(const void *data, CC_LONG len, unsigned char *md)`;
`CC_LONG` is `uint32_t` and the output length is 32 bytes. The SDK's
`usr/lib/libSystem.B.tbd` exports `_CC_SHA256`, so the binding uses the
existing `"c"` import unit without a project shim or added framework link.

`digest_selftest.ve` compares output to `shasum` for empty, known text,
embedded-NUL binary, Unicode, backslash/newline filename, and a file just
above the 1 MiB fast-path bound. The final case exercises the size check and
fallback without loading the large file into a Veyra byte array. Performance
measurement is reported separately from correctness evidence; no speedup is
claimed from source inspection alone.
