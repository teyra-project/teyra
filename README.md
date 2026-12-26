# Teyra

Teyra is a native programming language with checked ownership, asynchronous I/O, JSX, and a reactive standard library. Its toolchain includes a formatter, linter, test runner, and language server.

**Release Preview · 0.106.0**

- [The Teyra Book](https://movpushmov.dev/teyra-language/en/book/)
- [SDK guides](https://movpushmov.dev/teyra-language/en/sdk/)
- [Установка и документация](https://movpushmov.dev/teyra-language/)
- [Release previews](https://github.com/teyra-project/teyra/releases)

## Install

For macOS or Linux, use the Preview installer from a terminal.

~~~sh
curl -fsSL https://movpushmov.dev/teyra-language/install.sh | sh
~~~

For Windows, use PowerShell.

~~~powershell
irm https://movpushmov.dev/teyra-language/install.ps1 | iex
~~~

Open a new terminal and run `teyra --version`. Use `teyra self-update` to update the installation.

## Build the compiler

Use an installed Teyra Preview compiler, Clang, and the native toolchain for your host.

~~~sh
mkdir -p build
teyra build compiler/main.te --prod -o build/teyra
./build/teyra --version
~~~

The implementation lives in `compiler/`, the standard library in `std/`, platform runtime code in `native/` and `runtime/`, and automated tests in `tests/` and `compiler/tests/`.

Standard packages keep their entry point in a package directory. For example, `std/text` loads `std/text/index.te`. Package tests and probes live beside their implementation. Developer manifests in `std/overlays/` set `sourceRoot` to `..` to select the library tree.

~~~sh
TEYRA="$PWD/build/teyra" tools/conformance_all.sh
~~~

## License

Teyra and its VS Code extension are available under the [MIT License](LICENSE).
Third-party components retain their own licenses and copyright notices.
