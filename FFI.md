# Calling native code from Teyra

Use a C ABI for a native dependency. Choose how to resolve each symbol based on when it must be available.

| Need | Declaration | Where failures surface |
| --- | --- | --- |
| A required symbol from a local archive | `import native fn … from "static"` and `--link-archive` | During the native link |
| A required system function | `import native fn … from "c" as "…"` or a supported system library | At runtime if the symbol cannot be resolved |
| A library selected at runtime, with recoverable load errors | `std/ffi/library` and a typed import `from "pointer"` | `openDynamicLibrary`, `symbol` and `symbolAddress` return `Result` |
| A function for a C caller | `export native fn` and `teyra build --lib` | Build the caller against the generated header |

The following examples use a local test library and print `42`. Compile both sides for the same architecture and C ABI. For C++ use an `extern "C"` boundary that handles all exceptions internally.

Save this as `counter.c`.

```c
#include <stdint.h>
#ifdef _WIN32
__declspec(dllexport)
#endif
int32_t counter_add(int32_t a, int32_t b) { return a + b; }
```

## Link a required archive

Declare the exact C signature in `main.te`. The alias is the C symbol name without a platform prefix.

```te
import { print } from "std/io";
import { toString } from "std/text";

import native fn add(a: i32, b: i32): i32 from "static" as "counter_add";

fn main(): int {
    const answer = unsafe add(35, 7);
    print(toString(int(answer)));
    return 0;
}
```

On macOS or Linux run these commands in the same directory.

```sh
clang -c counter.c -o counter.o
ar rcs libcounter.a counter.o
teyra run main.te --prod --link-archive libcounter.a
```

On Windows use a shell with the target toolchain available.

```powershell
clang -c counter.c -o counter.obj
llvm-ar rcs counter.lib counter.obj
teyra run main.te --prod --link-archive counter.lib
```

- Pass `--link-archive` once per file to `build` or `run`, in link order. Place an archive before the dependencies it references. Up to 32 paths and 256 MiB in total are accepted.
- Supply regular ar or COFF archives with embedded objects. Thin archives, raw object files and linker options are invalid. The compiler checks the container header and the linker resolves actual members. Use ordinary C identifiers outside `vr_` and `__teyra_`.
- This path supports one hosted desktop target without a pinned target bundle. Mobile and multi-target runs reject the flag. System libraries may still load dynamically.
- With `teyra run main.te --dev --watch --link-archive libcounter.a`, replacing the archive triggers a relink even if no `.te` file changed. Each link takes a fresh private snapshot. A failed link leaves the last executable in place. A successful relink restarts the watched process, so in-memory state may be lost.

## Load an optional library

Use only a trusted absolute path and trusted dependencies. Loading can execute native initializers before the first symbol lookup. The command-line path below is for a local test. In an application choose the path from a trusted installation location.

Save this as `optional.te`. The first parameter of a `"pointer"` import selects the function to call. The C function receives only the remaining arguments.

```te
import { Pointer } from "std/ffi";
import { openDynamicLibrary, symbolAddress } from "std/ffi/library";
import { print, eprint } from "std/io";
import { args } from "std/process";
import { toString } from "std/text";

import native fn add(address: Pointer, a: i32, b: i32): i32 from "pointer";

fn run(): Result<int, string> {
    const input = args()?;
    if input.length != 1 {
        return Err("Pass a trusted absolute library path");
    }

    const library = unsafe openDynamicLibrary(input[0])?;
    defer {
        library.close();
    }

    const symbol = library.symbol("counter_add")?;
    defer {
        const _ = symbol.release();
    }

    const address = unsafe symbolAddress(symbol)?;
    return Ok(int(unsafe add(address, 35, 7)));
}

fn main(): int {
    return match run() {
        Ok(answer) => {
            print(toString(answer));
            0
        },
        Err(message) => {
            eprint(message);
            1
        }
    };
}
```

Build the shared library and pass its path after `--`.

```sh
# macOS
clang -dynamiclib counter.c -o libcounter.dylib
teyra run optional.te --memory-check -- "$PWD/libcounter.dylib"

# Linux
clang -shared -fPIC counter.c -o libcounter.so
teyra run optional.te --memory-check -- "$PWD/libcounter.so"
```

```powershell
# Windows
clang -shared counter.c -o counter.dll
teyra run optional.te --memory-check -- (Resolve-Path .\counter.dll).Path
```

### Keep the code alive

Every successful `library.symbol(name)` acquires a lease that keeps the library loaded. The two `defer` blocks release it and close the library even on early return.

- `library.close()` stops lookups through all aliases immediately. Existing symbols stay callable. A callback may request closure while its caller is still executing in the library.
- `symbol.release()` returns `true` once. Clones share that release. Call `library.symbol(name)` again before closing to obtain an independent lease.
- `symbolAddress(symbol)` checks that the lease is active when returning the raw pointer. A copied pointer has no lifetime tracking. Keep the lease active until every call has returned and every native user of that address has stopped. Releasing it during a callback can unload the code the callback will return to.
- Call `close`, `release` and lookup methods on the owning executor. If the library retains a callback or starts a worker, unregister it and wait for outstanding work before releasing the last symbol. `closed()` reports completion of Teyra's unload request. Other loader references can still keep the module resident.

See the [reentrant callback example](tools/tests/fixtures/native-reentrant-close.te) and its [C test library](tools/tests/dynamic-library.test.mjs).

## Call Teyra from C

Save this as `provider.te`.

```te
export native fn counter_add(a: i32, b: i32): i32 => a + b;
```

On macOS, `teyra build provider.te --lib --prod -o provider.dylib` writes `provider.dylib` and `provider.h`. Include the generated header in `consumer.c`.

```c
#include "provider.h"
#include <stdio.h>

int main(void) {
    int answer = counter_add(35, 7);
    teyra_shutdown();
    printf("%d\n", answer);
    return answer == 42 ? 0 : 1;
}
```

Link the consumer with a search path for the adjacent library.

```sh
clang consumer.c ./provider.dylib -Wl,-rpath,@loader_path -o consumer
./consumer
```

Call `teyra_shutdown()` after all callers and callbacks have finished, before unloading the library. Match every allocation with the release function specified by its producer. Reserve `teyra_free` for buffers whose API explicitly assigns that deallocator.

## Check the boundary

Use fixed-width C types such as `int32_t` for `i32`. Verify the return type, parameter order, calling convention and layout against the native header. A successful lookup only establishes that a symbol exists. A wrong declaration can corrupt memory even if Teyra accepts the types.

Keep unsafe calls inside a small wrapper. Validate lengths, nullability, ownership and the native error convention there. For example, `utf8` from `std/ffi` allocates a terminated buffer and rejects embedded NULs. Release the buffer with `free` from the same package after its last use. A retained pointer must outlive every native operation that can access it.

Run the integration tests from this repository with a compiler built from the same revision.

```sh
node --test tools/tests/ffi-guide.test.mjs tools/tests/static-archive.test.mjs tools/tests/dynamic-library.test.mjs
```

The guide test compiles the examples directly from this page. The tests use `TEYRA`, `CC` and `AR` when set and build local fixtures in temporary directories.
