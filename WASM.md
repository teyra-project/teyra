# WebAssembly with Teyra

Use a core module for a numerical kernel or a byte-level ABI. A component
describes the boundary in WIT, including strings, records, variants,
resources and interfaces. Both formats run in the optional
[in-process provider](runtime/wasm-host/README.md).

Preview 9 includes the WIT generator, validator, native provider and a
runner for standalone exports. After `teyra self-update`, try the
[typed guest](#typed-guest-and-client) with the direct backend. No separate
Rust, Wasmtime or WASI SDK installation is needed for that example.

When building from source, keep the compiler and SDK at the same revision. Component commands write
to **new** files and directories. Use fresh output paths on subsequent runs.
Check the local [toolkit](runtime/wasm-host/TOOLING.md) with
`node tools/wasm-toolkit.mjs doctor` from the repository root.
For native archives and shared libraries, see the [native FFI guide](FFI.md).

## One program, two backends

Save this as `pixels.te`. The host writes to `input`. Only the guest sees
`buffer`. The two memories have independent bounds and page counts.

```te
@wasm(backend: "direct", features: "bulk-memory")
@wasmMemory(name: "input", initial: 1, maximum: 2, visibility: "export")
@wasmMemory(name: "buffer", initial: 1, maximum: 1)

import native fn moveBytes(dst: i32, src: i32, n: i32): void from "wasm/memory.buffer.input" as "copy";
import native fn read(at: i32): i32 from "wasm/memory.buffer" as "load8";

export native fn sample(at: i32): i32 {
    unsafe moveBytes(0, at, 1);
    return unsafe read(0);
}
```

```sh
teyra build pixels.te --lib --target wasm32-unknown-unknown -o pixels.wasm
teyra build pixels.te --lib --target wasm32-unknown-unknown \
  --wasm-backend llvm --wasm-opt 3 --wasm-stack 65536 \
  --wasm-memory input:2:4:export -o pixels-llvm.wasm
```

Both paths emit instructions with memory indices. The direct path emits
the module without LLVM or a linker. The LLVM path resolves memory
operations after linking. Ordinary pointers and the canonical ABI use
memory zero. Run this example in Node with multi-memory support.

```js
import { readFile } from 'node:fs/promises'

for (const name of ['pixels.wasm', 'pixels-llvm.wasm']) {
  const { instance } = await WebAssembly.instantiate(await readFile(name))
  const { input, sample } = instance.exports
  new Uint8Array(input.buffer)[7] = 42
  console.log(sample(7))
}
```

## Configuration

Place directives before imports in the entry file. CLI values override source
values by key. Memory names identify individual overrides. Unknown flags,
duplicates within a layer, invalid alignments and unsupported combinations
produce diagnostics.

| Entry directive | CLI | Values |
| --- | --- | --- |
| `@wasm(backend: "llvm")` | `--wasm-backend` | `llvm` or `direct` |
| `@wasm(optimize: 2)` | `--wasm-opt` | `0` through `3`, `s`, `z` on LLVM |
| `@wasm(stackBytes: 65536)` | `--wasm-stack` | 1024–524288, multiple of 16 on LLVM |
| `@wasm(primaryBytes: 16777216)` | `--wasm-primary-bytes` | 1–128 MiB, in 65536-byte increments, on `wasm32-unknown-unknown` |
| `@wasm(primary: "private")` | `--wasm-primary` | `private` or `export` |
| `@wasm(features: "bulk-memory,simd128")` | `--wasm-features` | Comma-separated names or `none` |
| `@wasmMemory(name: "input", initial: 1, maximum: 2)` | `--wasm-memory input:1:2:private` | Page counts and visibility |

LLVM accepts `bulk-memory`, `simd128`, `relaxed-simd` with `simd128`, `sign-ext`,
`nontrapping-fptoint`, `multivalue`, `mutable-globals` and `multimemory`.
Direct generation accepts `bulk-memory`, `multimemory` and `multivalue`.
Omitting the list lets LLVM select the SDK defaults. For a baseline
wasm32 core without named memories, select `--wasm-features none`.
This also compiles the heap copy and fill routines for the MVP instruction
set. Test the resulting core with `wasm-tools validate --features=mvp`.
Named memories require multi-memory. Component wrappers and dynamically
linked libraries can have separate requirements.
No arbitrary command strings flow from source to the toolchain.

For internal calls, the direct backend passes a mutable scalar local or
parameter to a function such as `fn bump(n: &mut i32)` and writes the
updated value back as a hidden result. A function can return a value
and update multiple arguments with the default features. On baseline
Wasm the compiler transfers extra results through private instance slots
after cleanup and saves them in the caller before any other call. Select
`--wasm-features multivalue` to use multiple stack results. External scalars always
cross the boundary by value. See [direct value exports](#direct-value-exports)
for records, strings, lists, options, variants and results.

A page holds 64 KiB. Up to 15 extra memories can reserve a combined maximum
of 2048 pages. Adding a memory enables multi-memory and makes the primary
memory private by default. Use `primary: "export"` when the host expects
`memory`. The primary memory defaults to a separate 1 MiB maximum.
`primaryBytes` sets its growth limit, independently of named memories.
The host may impose a smaller limit.

| `wasm/memory.NAME` operation | Arguments | Result |
| --- | --- | --- |
| `size`, `grow` | None or page delta | Pages, or −1 on failed growth |
| `load8`, `load8s`, `load16`, `load16s`, `load32`, `load64`, `loadF32`, `loadF64` | Byte offset | Integer or float, signed extension for `s` |
| `store8`, `store16`, `store32`, `store64`, `storeF32`, `storeF64` | Byte offset, value | `void` |
| `fill` | Destination, value, byte count | `void` |
| `copy` | Destination, source, byte count | `void` |

Use `wasm/memory.DEST.SOURCE` for a cross-memory copy. Out-of-bounds
instructions trap. See the [tested declarations](compiler/tests/fixtures/wasm/multi_memory.te).

## Typed guest and client

Create `world.wit`.

```wit
package example:greeting;

world service {
    export greet: func(name: string) -> string;
}
```

Create `main.te` with the implementation.

```te
export fn greet(name: string): string => "Hello, " + name;
```

```sh
teyra component bindings world.wit --guest ./main -o api.te
teyra component build api.te --wit world.wit --guest --wasm-backend direct --prod -o service.wasm
teyra component targets service.wasm --wit world.wit
teyra component run service.wasm --invoke 'greet("Ada")'
teyra component bindings service.wasm -o client.te
```

The invocation prints `"Hello, Ada"` in WAVE notation. It creates a fresh
store with a 128 MiB cumulative guest memory limit and a fuel allowance
of 100 million units. For a browser build, install jco and run
`teyra component web service.wasm -o web`. See [browser delivery](#linking-and-running).

The first binding command generates a **guest** entry point. Its header
lists the expected signatures. Import records and enums from `"./api"`
in `main.te`. Regenerate after changing the contract. Select the same
`--world` on both commands when there are multiple worlds.
The second binding command produces a **host** client for an app using
`std/interop/wasm/runtime`.

Both backends compile the generated guest. Use `--wasm-backend direct`
to emit the core without Clang, or `--wasm-backend llvm` to use the
default backend. The binding generator, WIT tools and runner are separate
steps. Keep the compiler, SDK and generator at the same revision.

Both adapters use a checked 128 KiB arena
in memory zero for flattened arguments, return storage, encoded strings
and list payloads. Teyra copies owned fields out before a nested import
reclaims its scratch space. Synchronous exports use a post-return hook.
An `async func` export uses the callback ABI and calls `canon task.return`
before reclaiming its result buffers. An oversized request traps. For an
existing custom core ABI, omit `--guest` and map exported and imported
functions explicitly.

The generated header records the canonical string encoding. It defaults to
UTF-16. When a world-level import or export uses a stream or future whose
payload contains a string, the generator selects UTF-8 for the entire world.
This includes nested strings, ordinary calls and interfaces sharing the same
types. Worlds with such channels only inside interfaces keep the UTF-16 default.
Regenerate the guest and rebuild the core together when the contract changes.
Teyra string lengths and offsets still count UTF-16 code units.
The generated code imports the checked transfer routines in
`std/interop/wasm/guest`. UTF-8 validates complete Unicode scalar values.
A call cannot use a result slot outside the live arena. Keep an owned
string across an await or a nested call. A wire address expires on rewind.

In an application, pass a `WitContract` with `guestModule: "./main"` to
`host.bindings`. Compile the resulting source as a freestanding core library.
Pass its bytes and that contract to `host.component` to wrap the core in
memory. An empty `guestModule` selects client generation and the ordinary
UTF-8 wrapping convention.

## Call a component from an application

Keep `service.wasm` and `client.te` from the greeting example in the same
directory. Create `host.te` and load the native provider once per store.
The application's configuration chooses this trusted native library.
The guest receives no filesystem, environment or WASI capabilities.

```te
import { Bindings } from "./client";
import { openWasmHost } from "std/interop/wasm/runtime";
import { readBytes } from "std/fs";
import { args } from "std/process";
import { eprint, print } from "std/io";

fn greeting(): Result<string, string> {
    const input = args()?;
    if input.length != 1 {
        return Err("Pass the absolute path to the Wasm provider");
    }

    const host = unsafe openWasmHost(input[0])?;
    defer { host.close(); }
    const instance = host.load("service", readBytes("service.wasm")?)?;
    const client = new Bindings { instance: instance };
    return client.greet("Ada");
}

fn main(): int {
    return match greeting() {
        Ok(text) => {
            print(text);
            0
        },
        Err(error) => {
            eprint(error);
            1
        }
    };
}
```

Run the application from that directory. The output is `Hello, Ada`.

```sh
teyra run host.te --memory-check -- "$(teyra component provider-path)"
```

In PowerShell, use `teyra run host.te --memory-check -- (teyra component provider-path)`.
The native application build needs the platform compiler toolchain. An
application that ships its own provider should pass the absolute path to
that trusted copy. Keep the store alive to reuse guest state between calls.

### Choosing a scalar or a generated boundary

For a synchronous `export native fn` matching an explicit WIT world, both
backends pass up to 16 scalar arguments directly. With 17 through 64
matching by-value parameters they pack a canonical parameter area.
This works in both directions for booleans, 8–64 bit signed and unsigned
integers and 32/64 bit floats, with a scalar or empty result. The compiler
checks the selected world, interface aliases and the direction of the call.

Use `--guest` for records, strings, variants, resources and async functions.
The wrapper for an existing core module (`component new`), a hand-written
parameter pointer and a 16-argument import with a separate result pointer
retain their original core signatures.

## Transfer a message and a single result

A `stream<T>` can transfer multiple items. A `future<T>` completes once.
For this example use a fresh directory. Save this as `channel.wit`.

```wit
package bench:channels;
world sender {
    import listen: func(events: stream<u32>, answer: future<u32>);
    import finish: func() -> u32;
    export verify: func() -> u32;
}
```

Save the following producer as `writer.te`. Each call to `pipe` creates a
reader and a writer. Transfer one end to the other component before sending.
The `listen` implementation starts both reads, so each write can complete immediately.

```te
import { WitStream, WitStreamWrite, WitFuture, WitFutureWrite, listen, finish } from "./api";

export fn verify(): u32 {
    let events = WitStream.pipe();
    let answer = WitFuture.pipe();
    const stream = events.takeWriter();
    const future = answer.takeWriter();
    listen(events.takeReader(), answer.takeReader());
    match stream.tryWrite(17) {
        WitStreamWrite.Sent => {},
        _ => { return u32(1); }
    }
    match future.tryWrite(25) {
        WitFutureWrite.Sent => {},
        _ => { return u32(2); }
    }
    const result = finish();
    stream.close();
    future.close();
    return result;
}
```

From this directory, set `TEYRA_REPO` to the checkout root and run the
following commands with `wasm-tools` and `wac` available. The
[consumer](runtime/wasm-host/tests/channel-reader.wat) adds the two values.
The final command prints `42`.

```sh
teyra component bindings channel.wit --guest ./writer -o api.te
teyra component build api.te --wit channel.wit --guest --prod -o writer.wasm
wasm-tools parse "$TEYRA_REPO/runtime/wasm-host/tests/channel-reader.wat" -o reader.wasm
teyra component plug writer.wasm --plug reader.wasm -o pair.wasm
teyra component run pair.wasm --invoke 'verify()'
```

In this example `listen` has already started both reads. In production,
retain the writer on `Pending` and retry when the reader can progress.
A future accepts one value. Closing its writer while the reader is live
and the value is pending traps. Release the reader you still own. Read the
[channel lifecycle](runtime/wasm-host/README.md#inside-a-generated-guest)
for cancellation, ownership and the last element of a stream.

### Await a producer

For a producer that may be late, declare a WIT `async func`. For example,
use this `world.wit` with the same guest generation and build commands.

```wit
package demo:reader;
world consumer {
    export receive: async func(input: future<u32>) -> result<u32, string>;
}
```

In `main.te`, an `async fn` can await both generated operations and
ordinary Teyra functions. Use `release()` to consume the completed read
and close the reader. A stream can also continue with `takeReader()`.

```te
import { WitFuture, WitFutureRead } from "./api";

async fn receiveOne(input: WitFuture): Result<u32, string> {
    const done = await input.readAsync();
    return match done.release() {
        WitFutureRead.Value(n) => Ok(n),
        _ => Err("no value")
    };
}

export async fn receive(input: WitFuture): Result<u32, string> =>
    await receiveOne(input);
```

Start the call with `startCall` so the producer can proceed while the
guest waits. For an async WIT import named `fetch`, the generated
`fetchAsync` companion lets other tasks run while the call is outstanding.
An ordinary `export fn` can still use `reader.read()` and
`writer.write(item)` inside a WIT `async func`.

Both backends support internal `async fn`, closures, `std/tasks` and
`std/channel` in freestanding `wasm32-unknown-unknown` libraries.
A [suspended expression](compiler/tests/fixtures/wasm/guest_resume.te)
retains its live operands and pending cleanup. The
[feed reader](runtime/wasm-host/README.md#collect-several-pages-in-one-guest-call)
shows concurrent imports, nested JSON values and cancellation. At a
raw core boundary use a synchronous `export native fn` and drive the
ready queue explicitly. A core can yield to its host by returning when
`runReady(limit)` reports zero. Resume after providing a wake source.
See the [core example](compiler/tests/fixtures/wasm/guest_tasks.te),
[waiting and cancellation](runtime/wasm-host/README.md#waiting-for-a-producer)
and [explicit timers](runtime/wasm-host/README.md#guest-timers).

An immediately awaited private, safe `async fn` with a declared result
can borrow a local or its stored fields. The owner stays alive until the
child finishes cleanup. Borrowing a temporary, an indexed element or a
dereference, storing the borrowed future, and conflicting mutable borrows
are rejected. Owned arguments may contain nested awaits, moves and
defaults. Their storage must be reference-free. The
[scoped await example](tests/fixtures/asynchronous/scoped_async_owned_arguments.te)
exercises evaluation order, early errors and cancellation during a call.

## WASI Preview 1 commands

The LLVM command target drives `async fn main()` until completion. The
logical return type is `int` or `void`. A synchronous `main` can also call
async helpers and drive them with `runReady`. Save this example as `wait.te`.

```teyra
import { writeStdout } from "std/io";
import { sleep } from "std/tasks";

async fn main(): int {
    await sleep(2);
    const _ = writeStdout("done\n");
    return 0;
}
```

```sh
TEYRA_CLANG="$WASI_SDK_PATH/bin/clang" teyra build wait.te --target wasm32-wasip1 -o wait.wasm
wasmtime run wait.wasm
teyra component build wait.te --wasi-command --prod -o wait-command.wasm
teyra component run wait-command.wasm
```

The executor runs one task at a time. Programs using `sleep` import
`clock_time_get` and wait on the earliest live deadline with
`poll_oneoff`. Async entry alone requires neither clock import. A stalled
root with no wake source traps. Cancellation of the root reports status 1,
within Wasmtime 52's accepted range of 0 through 125. Explicit integer
returns pass through unchanged. Shutdown cancels outstanding tasks, runs
their active defers and then closes default contexts before `proc_exit`.

The command uses the checked Preview 1 imports, including
`std/io.writeStdout` and `writeStderr`. User native imports and exports,
native worker threads, the Teyra test harness and memory instrumentation
are unavailable on this target. The task runtime is linked for reachable
async bodies and task operations. Scalar-only commands retain their
restrictions on closures and runtime descriptors. Use the freestanding guest ABI above
for WIT exports, futures and streams.

## Linking and running

| Task | Command or API |
| --- | --- |
| Wrap a core | `teyra component new core.wasm --wit world.wit -o app.wasm` |
| Inspect a binary | `teyra component validate app.wasm` and `teyra component wit app.wasm` |
| Match an import to a provider | `teyra component plug client.wasm --plug provider.wasm -o app.wasm` |
| Compose a graph | `teyra component compose app.wac --dep example:lib=lib.wasm -o app.wasm` |
| Build and link Wasm shared libraries | `component shared` and `component link`, including `--library`, `--libdl` and `--dl-openable` |
| Reuse running providers | `host.load` with `WasmImports.modules` |
| Link or compose in process | `host.link` and `host.compose` |
| Generate browser assets | `component web` with optional `--sync` or `--multi-memory` |

For a guest linked against a required symbol use
`teyra component link client.so --library math.so=provider.so --stack-size 65536 -o app.wasm`.
Use `--libdl --dl-openable math.so=provider.so` to opt into a guest
`dlopen("math.so", 2)` instead. These inputs must be Wasm shared libraries.
Only the supplied names are available to the guest.

Serve the web directory over HTTP. From the same origin, import `load`
from `./web/index.js`, await `load(imports)` and call the exported functions.
The generated `index.js` and `index.d.ts` expose
`load(imports, instantiateCore?, options?)`. It caches compilation and
creates a fresh instance with its own imports and internal state on each
call. Retrying a failed fetch builds a fresh cache. For synchronous startup
use `--sync` and `instantiate(resolveModule, imports)` with already compiled
`WebAssembly.Module` objects. The resolver and any custom core factory
must return synchronously. The `load` helper always returns a promise.

To call a JavaScript function that returns a promise from a synchronous
WIT world, enable JS Promise Integration (JSPI) on that path. For example,
`teyra component web client.wasm --async-import twice --async-export answer -o web`
allows the host to supply `{ twice: { default: async n => n * 2 } }`
to `load` and use `await api.answer(21)`. Select every entry point that can
reach the import. Repeat the options for other functions. Use
`interface#function` for members. The names come from the WIT world.
The generated entry point requires `WebAssembly.Suspending` and
`WebAssembly.promising` only when JSPI is requested. Selecting `--sync`
keeps instantiation synchronous. A selected export still returns a promise.

When using jco 1.44.0 with asynchronous results, point `TEYRA_JCO` to its
`dist/jco.js` or a symlink to that file. Only the recognized implementation
receives the workaround for a valid result address of zero. A component
runtime can directly load `service.wasm`.

## Prerequisites and scope

| Operation | Tool or configuration |
| --- | --- |
| Direct core build | Teyra alone, including direct value exports |
| LLVM with owned data | `WASI_SDK_PATH` pointing to the SDK root, or `TEYRA_CLANG` pointing to its Clang with matching libc and builtins |
| WIT validation and wrapping | Bundled `teyra-wasm-tools`, override with `WASM_TOOLS` |
| Bindings | `teyra-wit-bindgen` beside Teyra, on PATH or `TEYRA_WIT_BINDGEN` |
| Inferred ABI and shared libraries | `WASI_SDK_PATH` or `--sdk` |
| Standalone WAVE call | Bundled `teyra-wasm-run` or `TEYRA_WASM_RUNNER` |
| WASI command or guest arguments | `wasmtime` or `TEYRA_WASMTIME` |
| CLI composition and plug | `wac` or `TEYRA_WAC` |
| Browser tooling | `jco` or `TEYRA_JCO` |
| Native application host | Bundled [provider](runtime/wasm-host/README.md), located by `teyra component provider-path` |

`teyra component --help` lists commands. Choose `--wasi none`, `p2` or `p3` when
running from the CLI. With `--invoke` and no guest arguments, the packaged
runner handles standalone calls and `--wasi none`. It accepts WAVE calls
such as `numbers.id(42)`. An explicit `TEYRA_WASMTIME` selects the external
CLI even for standalone calls. Use `--wasi p2` or `--wasi p3` when the
guest needs WASI. The embedded API grants no implicit WASI imports.
Resource ownership, stream polling, cooperative asynchronous calls, quotas
and linking restrictions are described in the [runtime guide](runtime/wasm-host/README.md).

The direct emitter supports branches, loops, checked matches, static calls,
default arguments, scalar and aggregate borrows, panic traps and named
memory operations. Use `--wit` to supply the world for a direct component.
Inferred component builds and shared Wasm libraries use LLVM. Core multi-memory,
the Component Model and WASI are independent capabilities. Browser support
for optional proposals varies. See the [Component Model book](https://component-model.bytecodealliance.org/)
and [canonical ABI](https://github.com/WebAssembly/component-model/blob/main/design/mvp/CanonicalABI.md).

## Checked allocations in a core guest

```sh
teyra build compiler/tests/fixtures/wasm/guest_memory_check.te --lib --prod \
  --target wasm32-unknown-unknown --wasm-backend direct --memory-check -o checked.wasm
```

Both core backends support the allocation, string-copy and array-copy
counters from `std/testing`. Reading a counter does not allocate. Each
instance keeps its own counters and nested guards. Closing a guard twice or
performing a forbidden operation traps. Keep the flag on the build command.
A guest cannot enable instrumentation in a host through a source directive.

Use `liveAllocationCount()` before and after a workload in the same invocation.
A core guest can keep resources and pending work across calls and has no
implicit process exit. A live count can include those resources. Compare
deltas on the same backend. Direct modules count managed heap blocks and
payload copies on detachment. Retaining a shared value does not copy it.
Canonical wire buffers belong to a separate transfer arena. LLVM counts
successful allocations and reallocations and the clone operations of its
value runtime. See the [checked guest](compiler/tests/fixtures/wasm/guest_memory_check.te)
for queries, cancellation and nested guards.

## Direct value exports

Direct functions can work with records, generic structs, tuples, fixed and
dynamic arrays, UTF-16 strings, nullable values, data-carrying enums and
`Result`. Nested copies share storage until a write detaches the affected
path. The module owns its allocator and releases temporary values at scope
boundaries, including loop exits and early returns. When a last reference
dies, the allocator drops children iteratively. A 100,000-node tree needs
space for its nodes but does not require 100,000 nested calls. Static data,
incoming buffers, live values and outgoing buffers must fit together in
primary memory. Increasing its maximum leaves the static data budget and
individual canonical transfer limits unchanged. Out-of-bounds access and
allocation failure trap.

Inside a direct guest, [128-bit integers](compiler/tests/fixtures/wasm/direct_wide.te)
support checked arithmetic, shifts, decimal formatting, typed JSON and
[storage across suspension](compiler/tests/fixtures/wasm/guest_wide.te).
For a core export, split the integer into two `u64` words or use decimal
text. A 128-bit integer is not a core scalar lane.

Internal functions can return named functions and synchronous closures.
A closure keeps a snapshot of its captures. Checked callbacks support
mutable arguments under the same write-back rules as ordinary calls.
See the [callback examples](compiler/tests/fixtures/wasm/direct_callbacks.te)
for `map`, `filter`, `reduce`, `find`, `sort` and `sortBy`. Function values
stay inside the module.

Inside a module, [dynamic interfaces](compiler/tests/fixtures/wasm/guest_dynamic.te)
dispatch to checked implementations. [Properties](compiler/tests/fixtures/wasm/guest_properties.te)
support nested writes, compound assignments and grouped setters.
[Global state](compiler/tests/fixtures/wasm/guest_globals.te) belongs to one
module instance. Create a new instance when persistent state should start over.

Records support `keys()`, `values()`, `entries()` and `for key in record` in
the checked field order. [Record transforms](compiler/tests/fixtures/wasm/direct_field_maps.te)
use `mapFields` for a single borrowed callback over like-typed fields.
Use `mapRecord` for a mapper with a specialized method per field type.
`zipRecord` matches two inputs by field name, even if the declarations
are in different orders.

[User-defined operators](compiler/tests/fixtures/wasm/direct_operators.te)
call their checked overloads. A compound assignment evaluates its target
once. `key in map` and `key not in set` use the container's own `has` method.
`for key in map` snapshots live keys in insertion order.
[Custom maps and sets](compiler/tests/fixtures/wasm/direct_maps.te)
can supply separate hashing and equality callbacks with `makeBy` and need
no host entropy.

[`Owned`, `Shared` and `Weak`](compiler/tests/fixtures/wasm/direct_memory.te)
are private to the module. Cloning an owned value gives independent
storage on mutation. Cloned shared handles address one cell. Scoped
`read` and `write` callbacks allow nested readers and trap on conflicting
access. An expired weak handle stays expired even if a later allocation
reuses the original address.

Use `export native fn` with by-value parameters. Set
`@wasm(backend: "direct", primary: "export")` when exchanging aggregate
values with the host, especially alongside named memories. For a component,
provide the corresponding WIT world explicitly. The example below needs
`wasm-tools` to wrap the core module and Wasmtime to run it.

```sh
teyra component build compiler/tests/fixtures/wasm/direct_abi.te \
  --wit compiler/tests/fixtures/wasm/direct_abi.wit --world api \
  --wasm-backend direct --prod -o values.wasm
teyra component run values.wasm --invoke 'handle(label("hello"))'
# ok(label("✓hello"))
```

The [source](compiler/tests/fixtures/wasm/direct_abi.te) and
[WIT world](compiler/tests/fixtures/wasm/direct_abi.wit) also show a
`result` containing a variant whose payload is a list of records. A
component runtime handles allocation, encoding and post-return.

For a raw core caller, follow the wasm32 canonical ABI.

* Flatten up to 16 argument lanes. Larger parameter lists use a pointer
  to an aligned record. A result with multiple lanes returns a pointer.
  Records preserve field order. Arrays use a pointer and an element
  count. Fixed arrays also check the exact length.
* Strings cross the boundary as a pointer and UTF-8 byte count. Invalid
  UTF-8 and unpaired UTF-16 surrogates cannot cross this boundary.
  Internal string offsets count UTF-16 units.
* Enum cases use zero-based declaration order. Nullable unions map to
  `option`, with `none` at zero. For `result`, zero means `ok` and one means
  `err`. Other unions and recursive public layouts are unsupported.
* Allocate each input buffer with `cabi_realloc(0, 0, alignment, bytes)`.
  A nonempty range must fit in one live allocation. Input buffers are
  consumed by the next aggregate call, including calls that trap while
  lifting. Reacquire views of `memory.buffer` after possible growth.
* Copy an indirect result before calling `cabi_post_<export>(pointer)`
  exactly once. A pending result blocks other calls and allocations.
  The wrong pointer, wrong export or a second post-return traps.
  Aggregate calls cannot reenter from a suspended host import.

For example, given the core instance exports `e` and the `echo` function
in the source above, a JavaScript caller can round-trip a string as follows.

```js
const data = new TextEncoder().encode("α🙂")
const input = e.cabi_realloc(0, 0, 1, data.length)
new Uint8Array(e.memory.buffer, input, data.length).set(data)
const result = e.echo(input, data.length)
try {
  const view = new DataView(e.memory.buffer)
  const start = view.getUint32(result, true)
  const length = view.getUint32(result + 4, true)
  console.log(new TextDecoder().decode(new Uint8Array(e.memory.buffer, start, length)))
} finally {
  e.cabi_post_echo(result)
}
```

## Direct host imports

Declare a synchronous host function in a `wasm/` namespace. Pass strings,
arrays, records and variants by value. A WIT component provider and a raw
core host can both implement this [guest](compiler/tests/fixtures/wasm/direct_service.te).

```te
@wasm(backend: "direct", primary: "export")

import native fn echo(value: string): string from "wasm/test:strings/service" as "echo";

export native fn greet(name: string): string {
    const reply = unsafe echo(name);
    return "Hello " + reply;
}
```

For a component, supply the [WIT contract](compiler/tests/fixtures/wasm/direct_service.wit)
with `--world guest` and link an implementation of `test:strings/service`.
The adapter handles encoding and allocation. For the same guest as a raw
core module, instantiate the compiled bytes with an import object.

```js
const { instance } = await WebAssembly.instantiate(bytes, {
  "test:strings/service": {
    echo(pointer, length, out) {
      const { memory, cabi_realloc } = instance.exports
      const reply = cabi_realloc(0, 0, 1, length)
      new Uint8Array(memory.buffer).copyWithin(reply, pointer, pointer + length)
      const view = new DataView(memory.buffer)
      view.setUint32(out, reply, true)
      view.setUint32(out + 4, length, true)
    }
  }
})
```

The host receives up to sixteen flat arguments or one pointer to an input
record. For a result with more than one lane the guest supplies an extra
final pointer to a return area. Write the result there and return void.
For a single lane return the scalar directly.

Allocate nonempty result strings and list data with the guest's
`cabi_realloc` during the current import. The guest checks the ranges,
copies the result and reclaims the temporary buffers. Argument addresses
expire when the call returns. Only `cabi_realloc` can reenter the guest
during an aggregate import. Use `Result<T, E>` for recoverable host errors.
If the host itself throws, discard the interrupted instance.

See [the import examples](compiler/tests/fixtures/wasm/direct_imports.te)
for nested lists, tagged replies and mixed scalar calls.
