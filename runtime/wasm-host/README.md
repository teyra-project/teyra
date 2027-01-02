# In-process WebAssembly for Teyra

Applications choose this optional native provider when they need persistent Wasm instances, host functions,
WIT validation or a Component Model runtime. The compiler and ordinary SDK programs have no Rust build step.
The provider uses the Wasmtime 52 component API, wit-parser, wit-component, wasm-compose, wat,
wasmparser and wasm-encoder.

## Use the installed provider

From Preview 9 onward, `teyra component provider-path` prints the absolute
path to the library for the installed compiler. Pass this path as application
configuration and call `unsafe openWasmHost(path)`. A deployed application
should bundle the library for its own CPU and OS together with
`WASM-NOTICES.txt`. An update can change the path of the development copy.

The CLI can invoke a standalone export using the same engine and a fresh
store per command. To retain state or supply imports, use a `WasmHost`
inside your application. See the [complete example](../../WASM.md#call-a-component-from-an-application).

## Build and verify

For a source build, run the following from this directory with a current stable Rust toolchain.

```sh
cargo build --release --locked
cargo test --locked
```

The file under `target/release` is `libteyra_wasm_host.dylib` on macOS, `libteyra_wasm_host.so` on Linux
and `teyra_wasm_host.dll` on Windows. Use the native architecture of the **host process**, even when the
guest is `wasm32`. Keep the provider at a trusted location controlled by the application.
Build against the SDK from the same checkout. Cargo also builds `teyra-wasm-run`
and `teyra-wit-bindgen` for the host architecture.

To test all the way from Teyra, run `node --test tools/tests/wasm-runtime.test.mjs` from the repository root.
Set `TEYRA` to the compiler, `TEYRA_WASM_PROVIDER` to the absolute provider path and `WASM_TOOLS`
to `wasm-tools` if that tool is outside `PATH`.
See the [host test](../../compiler/tests/fixtures/wasm/embedded_host.te) for a complete program and the
[mod test](../../compiler/tests/fixtures/wasm/embedded_mods.te) for two stores with independent counters.

## Typed bindings

The same Cargo build produces `teyra-wit-bindgen`. Put it next to the compiler or on `PATH`,
or set `TEYRA_WIT_BINDGEN` to the trusted executable. Choose an interface before loading a guest.

```wit
package demo:math;
world client {
  import twice: func(x: s32) -> s32;
  export answer: func(x: s32) -> s32;
}
```

```sh
teyra component bindings demo.wit --world client -o call.te
```

A WIT package directory with `deps`, a binary WIT package and a compiled component are also accepted.
Omit `--world` for a compiled component. An application can read the same source as a string with
`host.bindings(contract)?`, `host.bindings(componentBytes)?` or `host.bindings(packageBytes, world)?`.
These calls perform no file I/O. The compiler never executes a guest to infer its interface.

```te
import { Bindings, Imports } from "./call";
import { openWasmHost, WasmHostOptions } from "std/interop/wasm/runtime";

fn twice(x: i32): Result<i32, string> => Ok(x * i32(2));

fn answer(path: &string, bytes: &u8[]): Result<i32, string> {
    const imports = new Imports { twice: twice };
    const options = new WasmHostOptions { onImport: call => imports.dispatch(call) };
    const host = unsafe openWasmHost(path, options)?;
    defer { host.close(); }
    const api = new Bindings { instance: host.load("app", bytes, imports.grants())? };
    return api.answer(i32(21));
}
```

The outer `Result` reports a failed host call. A WIT `result` becomes a second, typed `Result`.
Options use distinct `None` and `Some` cases at every level. Maps use arrays of key/value records.
Flags are named booleans. Borrowed resources use a reference, owned arguments transfer the token.
The runtime rejects stale tokens, including copies of a token that has already moved.
Generated imports accept the same nested handles as exports. A callback may retain an owner,
return it once, or release it through the host after the callback returns. A borrow expires as
soon as the callback returns. Keep the host alive while its handles are in use.

For an imported WIT resource, implement the constructor, methods and drop callback in the
application. In the [ticket example](../../compiler/tests/fixtures/wasm/host_resources.te),
`Ticket.fromId(n)` creates a new owner in a callback result. `key.hostId()?` reads the
application's ID. `apiDropTicket` frees the application entry exactly once on release. The
generated `grants()` includes the resource and its destructor. The low-level equivalent is a
`[resource-drop]ticket` function grant on the same interface and a result of `{"$new":42}`.
IDs are unsigned 32-bit numbers and must be unique among live resources of the same type.
They never expose a guest pointer. Release or explicitly clean up remaining application
entries before closing a host, which discards the store without invoking more callbacks.
When importing several generated modules, alias each `Bindings` type as in the
[multi-component test](../../compiler/tests/fixtures/wasm/typed_components.te).

Run `node --test tools/tests/wasm-bindings.test.mjs` with the same environment as the runtime test
and `TEYRA_WIT_BINDGEN` set. The suite checks WIT, equivalent component binaries, generated imports,
resource ownership, async channels and the canonical ABI.

## Calling a component

```te
import { openWasmHost, WitContract } from "std/interop/wasm/runtime";
import { readBytes } from "std/fs";
import { Json } from "std/json";

fn echo(provider: &string, file: &string): Result<Json[], string> {
    // Only the application may choose this native library.
    const host = unsafe openWasmHost(provider)?;
    defer { host.close(); }

    const bytes = readBytes(file)?;
    const declared = new WitContract {
        source: "package sample:echo; world library { export echo: func(text: string) -> string; }"
    };
    const _ = host.targets(bytes, declared)?;
    const api = host.load("example", bytes)?;
    return api.call("echo", [Json.String("Hello")]);
}
```

- `resolveWit` resolves a package and dependencies, supplied as WIT text in dependency order.
  Use `world` to disambiguate multiple worlds. `wit` decodes a binary's interface. `targets` checks the
  whole world, including imports. `component` wraps a core module using the contract's encoding.
- `load` retains an instance until the store closes. Names are unique per store. Choose distinct stores for
  untrusted peers. Each mod receives a new store through `ModHostOptions.wasmHost` on POSIX.
  For core modules use `WasmImports.modules` to reference explicitly loaded providers by their namespace.
  For components, connect live providers or compose before loading. Grant individual host
  functions with `WasmImports.functions`
  and supply `WasmHostOptions.onImport`. A callback is synchronous and must return one item per result.
  Calls into another host during the callback are rejected on that executor.
- `call` accepts an export, a list of arguments and optionally the exact exported interface name.
  Results are a list. `callInteger` checks the one-number case. `callWave` accepts and returns WAVE strings
  for value types. Use `call` for resource-bearing signatures.
- `pages`, `grow`, `readMemory` and `writeMemory` work on exported core memories, with byte offsets
  and 64 KiB pages. Private memories count towards the same quota.
- A module retains its host. `close` invalidates all aliases. Release resources before closing.
  A trap can poison a component instance. Open a fresh store before retrying a trapped component.

### Calling a component that waits for another event

Use `startCall` on a component when the result depends on a later interaction with the same store.
It returns a `WasmTask`. The no-argument and positional forms match `call`. For an interface use
`module.startCall("double", args, "example:jobs/worker")`. An owned argument moves to the task.
Borrowed resources cannot be released or consumed until you collect or discard the result.

The following sequence uses [async.wat](tests/async.wat) and
[wait-for-number.wat](tests/wait-for-number.wat) loaded into the same host.

```te
import { WasmModule } from "std/interop/wasm/runtime";
import { integer } from "std/json";

fn doubleLater(sender: &WasmModule, receiver: &WasmModule): Result<int, string> {
    const input = sender.call("number")?;
    const task = receiver.startCall("double", input)?;
    const first = task.poll()?;
    if first.done { return Err("expected a pending task"); }
    sender.call("resolve", [integer(21)])?;
    sender.call("finish")?;
    const answer = task.poll()?;
    if !answer.done || answer.values.length != 1 { return Err("missing result"); }
    return match answer.values[0].asInt() {
        Ok(value) => Ok(value),
        Err(error) => Err(error.message)
    };
}
```

Generated bindings for an async WIT export also include a typed entry point such as
`api.startDouble(input)?` and a `poll()` method returning `DoubleState.Pending` or
`DoubleState.Ready(value)`. A store can retain 32 tasks. Guest execution advances during calls into
the store, including polls. Schedule another poll after an event or a cooperative yield.
There is no background thread. Fuel limits each turn, including a poll.

A result can be collected once. Use `task.discard()` to release a completed result, including
nested owned values. It returns an error for a pending task and preserves its handle. Wasmtime 52
only supports hard cancellation of a running component call by closing its entire store.
Use a separate store per independently cancellable job. A stalled synchronous request quarantines
the store so that later calls cannot resume abandoned work. Close that host before retrying.

### Wiring components in an application

Use `WasmImports.modules` to reuse providers which are already running in the current store. This
preserves the provider's memory, globals and resource tables. For example, load
[provider.wat](tests/provider.wat) and [consumer.wat](tests/consumer.wat) as separate binaries.

```te
import { WasmHost, WasmImports } from "std/interop/wasm/runtime";

fn linked(host: &WasmHost, math: &u8[], consumer: &u8[]): Result<i64, string> {
    host.load("math", math)?;
    const grants = new WasmImports { modules: ["math"] };
    const client = host.load("client", consumer, grants)?;
    return client.callInteger("answer", 20);
}
```

A root function selects a unique same-name export. An interface selects a whole matching exported
interface or the root of a provider loaded under that interface name. Parameter names, types, results
and the WIT async flag must agree. Missing, duplicate, ambiguous and unused providers fail during
loading. Granting a provider does not grant any of the process's files or environment.

A client can call synchronous and asynchronous providers in the same function. Both use the
store's event loop. Synchronous canonical calls wait for their result. An asynchronous export
can suspend while another client is loaded. For example,
[mixed-client.wat](tests/mixed-client.wat) passes the result of `twice` to `later`.
Use `startCall` and `poll` if the caller must drive other work before the result becomes ready.

Live links also share nominal resource types and constructors. The
[ticket client](tests/ticket-client.wat) imports a resource from the [issuing component](tests/tickets.wat).
A handle can move through another client and back into its owner. The defining instance runs the
destructor when the client releases it. The host drains deferred drops before the next live provider
call and before the application regains control. A resource of the same name from a different
instance cannot be substituted.

The host validates the original WIT signatures, then prepares a private, schedulable copy when a
synchronous import needs a live provider. It leaves the supplied files and core module code
unchanged. A failed link does not invalidate previous clients or pending calls. Handles stay
local to their host. Use `compose` to rename edges or build a standalone component with fresh
provider state.

A component may depend on other components, including ones generated in other languages. To satisfy
same-name imports from in-memory binaries, pass the entry and named dependencies to `compose`.
No library name is resolved on the host filesystem. Automatic matching requires one unambiguous
provider per matched name. Unmatched imports stay visible to the caller.

```te
import { WasmHost, WasmBinary } from "std/interop/wasm/runtime";

fn answer(host: &WasmHost, entry: &u8[], math: u8[]): Result<i64, string> {
    const dependencies = [new WasmBinary { name: "math", bytes: math }];
    const combined = host.compose(entry, dependencies)?;
    const app = host.load("combined", combined)?;
    return app.callInteger("answer", i64(20));
}
```

For explicit wiring use `host.compose(entry, dependencies, connections)`. Each `WasmConnection` selects
a dependency by `source`, the provided `exportName`, the destination dependency by `into`, and the
required `importName`. An empty `into` targets the entry. An empty `exportName` passes the complete
source instance. Every supplied dependency must contribute to the entry through an acyclic graph.
Wiring checks the component types. The entry and up to 31 dependencies share one transfer limit.

For position-independent core libraries use `host.link(libraries)`. Supply `WasmBinary` values including
the client and its providers, all with `dylink.0` metadata. Embed the WIT world in the client first.
Use `WasmLinkOptions { libdl: true }` and set `dlOpenable: true` only on libraries the guest can look up
by name. The guest uses its own Wasm address space. An example of both paths is in
[embedded_link.te](../../compiler/tests/fixtures/wasm/embedded_link.te). Run the component CLI test
with `TEYRA_WASM_PROVIDER` and `WASI_SDK_PATH` to exercise guest dynamic lookup in the built-in host.

### Values

| Guest type | In `call` |
| --- | --- |
| Integer | Exact JSON integer. Preserve the decimal token for `u64`. Core results are signed bit patterns. |
| Float | Number, `"nan"`, `"inf"` or `"-inf"` |
| Core `v128` | 16 little-endian bytes |
| Bool, string, character, enum | JSON boolean or string. A character is one Unicode scalar. |
| List, tuple, flags | Array, positional for tuples and names for flags |
| Record | Object with the declared field names |
| Variant | Single-key object such as `{"found":42}`. Use `null` for an empty payload. |
| Option | `null` or `{"some":value}`, including nested options |
| Result | `{"ok":value}` or `{"err":value}` |
| Resource, future, stream, error context | Opaque handle scoped to the store |

An owned handle moves at the call boundary. A borrow can be reused. Call `host.release(handle)` for unused
handles. A handle cannot be borrowed and consumed in the same call. Never persist tokens or pass them to another host. Before the first read you can forward a future or stream to another
component in the same store. To subscribe from the application, call
`host.poll(handle)` or `host.poll(handle, limit)` to receive a `WasmRead`. An empty `values` array with
`done == false` means pending. Process the final batch even when `done` is true. Completion retires
the handle, and `host.release(handle)` cancels an unfinished reader. The first poll takes the
handle for reading. Each poll returns at most 256 items by default (range 1..65,536).
Unit, scalar, string and byte-list queues share a 4 MiB budget. Structured readers transfer one item
per poll, including records, variants, lists and owned resources. Each uses a bounded canonical ABI
buffer charged to the store's linear-memory quota. Up to 16 adapters per store are reused by payload
type and channel kind. A channel can carry resources defined in a nested component or a live provider.
The reader checks each resource's owner before taking the channel. It uses the same drop
path as a direct live call, including when cancelled. No native pointer is passed to the guest.
Release an owned item exactly once. Cancelling a pending read also releases items that arrived
before the cancellation was processed.

Generated bindings provide `reader.poll(host)` and `reader.poll(host, limit)` with typed
`values` and `done` fields. A unit item is represented by `true` in the typed array.
See the [stream and future example](../../compiler/tests/fixtures/wasm/typed_components.te).
The host callback interface is synchronous.
`call` drives the call to completion on the calling thread. Keep long-running work off a UI executor.

## Inside a generated guest

`teyra component bindings world.wit --guest ./main -o api.te` writes both
the expected implementation signatures and the typed functions the guest
can import. Set `guestModule` on `WitContract` for the same ABI in
`host.bindings` and `host.component`. With `guestModule: "./main"`, the
generator and wrapper select UTF-16 by default. If a world-level function
carries a stream or future with strings anywhere in its payload, both use
UTF-8 throughout that world. The generated header records the selection.
Existing custom cores use UTF-8 by default.

| Operation | Lifetime |
| --- | --- |
| `let pair = WitStream.pipe()` or `WitFuture.pipe()` | Create two ends. Call `takeReader()` and `takeWriter()` once each. |
| `reader.poll()` | Return `Pending`, `Value(item)` or `Closed`. A stream can also yield `Last(item)` if the peer closed during transfer. Process that final item. |
| `writer.tryWrite(item)` | `Sent` indicates one transfer. For a stream, `Last` also indicates a completed transfer and a closed peer. Retry `Pending` after the peer can make progress. Stop on `Closed`. |
| `reader.read()` and `writer.write(item)` | Inside an `async func` export, wait for a peer. The result uses the same enum as `poll` or `tryWrite`. |
| `await reader.readAsync()` | Move the endpoint into a task. On completion, `done.release()` closes the reader and returns the typed status. For another read, inspect `&done.status` and use `done.takeReader()`. |
| `await writer.writeAsync(item)` | Move the endpoint into a task. Use `done.close()` to close and return the status, or `done.takeWriter()` to continue after inspecting it. |
| `reader.release()` | Release the reader unless ownership has already moved to another component. |
| `writer.close()` | Close a stream, or release a future writer after sending its result or observing a closed reader. |

The first type of each kind is called `WitStream` or `WitFuture` when
those names are available. See the generated file for the exact names.
Unit channels have no payload argument. If an item contains an owned
handle, `Pending(item)` and `Closed(item)` give the unsent item back to you.
A completed future is single-use. The canonical ABI traps on dropping
a writable future before its result is transferred or its reader is gone.

These calls operate on one item. The nonblocking forms synchronously
cancel a blocked copy and collect its outcome before reusing scratch
storage. For a nonblocking rendezvous, one side must already be waiting.
Avoid a loop that repeatedly tries a write while the reader has no
opportunity to run. The
[producer and consumer](../../WASM.md#transfer-a-message-and-a-single-result)
show how to hand both readers to a peer that starts the reads first.

Wasmtime 52.0.1 traps if one component reads and writes a non-numeric
future or stream within that same component. Transfer an endpoint to
a second component for strings, records and other compound payloads.
The [guest tests](../../tools/tests/wasm-guest.test.mjs) cover both
directions across a component boundary.

A guest can create an error context with `WitErrorContext.make(message)`,
inspect `context.debugMessage()` and call `context.release()` or transfer it.
Debug strings are for diagnostics. Hosts may redact details.

### Waiting for a producer

For an `async func` export, implement the generated signature with
`export async fn`. Both the direct and LLVM backends retain the live
operands, owned values and pending cleanup of a suspended coroutine. A generated import such as
`doubleAsync(input)` starts an async WIT subtask when scheduled. Save its
future before awaiting another operation to overlap them. The generated
header lists both the immediate and asynchronous forms of each export.
Regenerate bindings when updating the compiler and provider.

The adapter runs ready tasks cooperatively. When all are parked on WIT
operations, it returns a waitable set to the host. A callback resumes the
same coroutine on a transfer, an import result or cancellation. A yielding
task periodically hands control back to the host. A pending root with no
runnable task and no external wake source traps. Before returning a value
or acknowledging host cancellation, the adapter cancels unfinished work,
runs its cleanup and releases outstanding borrows. Cancellation detaches
each pending operation and settles its copy before its buffer can be reused.
Close completed endpoints explicitly or take them for the next operation.
An unclaimed completion is released when the invocation ends. The canonical
rule for future writers still applies even during cancellation.

An ordinary `export fn` remains valid for an `async func` export. Its
`reader.read()` and `writer.write(item)` suspend the entire invocation.
Use the asynchronous forms above when a sibling task must run or the host
must be able to cancel a waiting import. Use `poll` and `tryWrite` for a
synchronous WIT export.

On the application side, start the call with `startCall` (or the generated
`start…` method). A pending `poll()` gives control back to the application.
Let the producer act and poll again. Other callback exports on the same
instance can queue behind a waiting one. Arrange for the producer to run
in a different instance. The [integration test](../../tools/tests/wasm-wait.test.mjs)
exercises overlapping reads, writes and imports, a queued string call and
directly composed cancellation. A dynamic provider forwarded through a
separate host call has its own lifetime.

Results from the callback ABI flow through `canon task.return` before the
adapter frees its temporary buffers. Explicit cancellation uses
`canon task.cancel`. The checked 128 KiB arena is shared by overlapping
operations. Size workloads for the live arguments, results and any
host-allocated payloads that remain pinned until outstanding copies finish.
Browser engines and transpilers vary in their support for suspending imports.

### Collect several pages in one guest call

The [feed reader](tests/guest-feed.te) spawns a task per page, starts
each `fetchPageAsync` import and consumes the futures in request order.
Each task parses the response with `std/json`, skips drafts and validates
the title. `withTasksResult` cancels unfinished siblings when a task returns
an error. The example limits a batch to four pages. A production provider
should also bound the size of each page.

The [source](tests/guest-feed-source.te) uses local data so the example
runs offline. Replace it with any component implementing the same
[WIT contract](tests/guest-feed.wit). In an empty directory with
`TEYRA_REPO` set to this checkout, run

```sh
cp "$TEYRA_REPO/runtime/wasm-host/tests/guest-feed.wit" world.wit
cp "$TEYRA_REPO/runtime/wasm-host/tests/guest-feed-source.te" source.te
cp "$TEYRA_REPO/runtime/wasm-host/tests/guest-feed.te" reader.te
teyra component bindings world.wit --world source --guest ./source -o provider.te
teyra component build provider.te --wit world.wit --world source --guest --prod -o provider.wasm
teyra component bindings world.wit --world reader --guest ./reader -o api.te
teyra component build api.te --wit world.wit --world reader --guest --wasm-backend direct --prod -o api.wasm
teyra component plug api.wasm --plug provider.wasm -o feed.wasm
teyra component run feed.wasm --invoke 'headlines([1, 0])'
teyra component run feed.wasm --invoke 'headlines([2, 1])'
```

This example links an LLVM provider to a direct reader. Add
`--wasm-backend direct` to the provider build to run both sides without
Clang, or select LLVM for both. Use matching SDK and generator revisions.

The first call returns `ok(["🪐", "Возвращение", "Intro"])`. The second
returns `err("missing title")`. Try page 3 for a JSON error with a UTF-16
offset, or page 99 for an error from the provider.

Recursive values such as `Json` and a record containing an array of
children use an iterative queue for copying and destruction in the LLVM
guest. Inline recursion and strong reference cycles remain invalid.
Recursive application code still uses stack space. Reserve enough for
its maximum depth with `--wasm-stack` and account for the shared 1 MiB
limit on linear memory.

### Paint a frame after an await

In a core Wasm guest the host owns the window and schedules frames. Install
a `Shared<UiRenderBackend>` for the synchronous paint call. The
[rendering fixture](../../compiler/tests/fixtures/wasm/guest_render.te)
supplies the callbacks in Teyra and checks their arguments. A host integration
can forward those calls through explicit imports.

```teyra
import { sleep } from "std/tasks";
import { UiRenderBackend, clear, text, withUiRenderBackend } from "std/ui";

async fn paint(host: Shared<UiRenderBackend>): bool {
    await sleep(0);
    return withUiRenderBackend(host, () => {
        if !clear(7) { return false; }
        return text("雪🌿", 1.0, 2.0, 40.0, 16.0, 9);
    });
}
```

Use `withUiRenderDrawing` for operations such as `textWidth` that need a
`UiRenderDrawing`. With no backend, primitive drawing returns `false`,
text measurements return `-1.0`, and `window` returns an error. Ask the host
for another frame explicitly. `requestRedraw()` has no native window in this guest.

### Guest timers

Freestanding Wasm acquires no clock by default. In `std/tasks`, `sleep(0)`
yields once. For a positive duration, `trySleep(ms)` returns an error when
there is no timer and `sleep(ms)` traps. Provide a function of type
`fn(int): Future<null>` to `withSleepProvider(timer, body)`. Tasks spawned
inside `body` inherit the timer. For a positive deadline without a provider,
`std/channel.withTimeout` cancels its input and returns a ready `Err` with
the same message as `trySleep`. A ready input wins a zero deadline.

To measure elapsed time, `std/time.monotonicNanos()` imports
`wasi:clocks/monotonic-clock@0.2.0.now` in a core guest. For a timestamp,
`unixMillis()` imports `wasi:clocks/wall-clock@0.2.0.now`. The host receives
an eight-byte-aligned result pointer and writes unsigned seconds at offset
0 (64 bits) and nanoseconds at offset 8 (32 bits), both little endian.
See the [host test](../../tools/tests/wasm-memory-check.test.mjs) for a
JavaScript implementation. Neither read schedules a timer.

Call `runReady` from the host-facing entry point. Calling it recursively
inside a running task returns an error. Wait for the task's future with
`await` inside a coroutine.

The [WIT contract](tests/guest-clock.wit) and [guest](tests/guest-clock.te)
use the WASI 0.3 monotonic clock. In an empty directory with `TEYRA_REPO`
set to this checkout, run the example with a WASI 0.3 capable CLI.

```sh
cp "$TEYRA_REPO/runtime/wasm-host/tests/guest-clock.wit" world.wit
cp "$TEYRA_REPO/runtime/wasm-host/tests/guest-clock.te" main.te
teyra component bindings world.wit --guest ./main -o api.te
teyra component build api.te --wit world.wit --guest --prod -o clock.wasm
teyra component run clock.wasm --wasi p3 --invoke 'verify(10)'
```

The result is `10` after the guest checks elapsed time, timeout of a
pending input and cancellation of an unused timer.

## Execution limits

The separate CLI supports `teyra component run --wasi none|p2|p3`.
The embedded store grants no implicit WASI, files, environment or network. The caller is responsible for the authority
and execution time of each explicitly granted native callback. The default fuel is ten million units per
request. The default combined linear-memory quota is 64 MiB, configurable from 64 KiB to 512 MiB.
At most 32 modules, 64 MiB of loaded binary input, 16 MiB per binary transfer, 4 MiB per command,
256 KiB per callback, 4096 callbacks per request and 4096 live handles are supported.
Fuel measures guest instructions. Compilation, native callback work and the host's own memory
are outside that budget. Run hostile input in a separate OS-constrained process when those limits matter.
