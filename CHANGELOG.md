# Changelog

All notable changes to Teyra are recorded here. Release Preview versions may change source compatibility.

## 0.106.0-preview.9 — 2027-01-02

- Build [WebAssembly](WASM.md) with LLVM or the direct backend. Set memory
  limits, features and independent memories in the entry module or the CLI.
  Use WIT to generate typed host clients and guest adapters. Both backends
  handle indirect scalar signatures, asynchronous calls and structured values.
- Run standalone component exports with `teyra component run --invoke`.
  The desktop packages include WIT tools, the runner and the
  [in-process host](runtime/wasm-host/README.md). Keep live provider state
  across calls, combine sync and async exports, pass resources across
  interfaces, and poll futures and streams. Browser delivery uses `component web`.
- Link guest shared libraries, compose components and grant individual imports.
  Native projects can also link a [static archive or shared library](FFI.md).
- Launch several development targets from one terminal, reload them together
  and reuse checked code after compatible edits. A new bundled UI runtime
  can replace the previous copy when its build receipt still matches.
- Search the SDK offline with `teyra sdk search`, inspect signatures and examples,
  or expose the same lookups over stdio with `teyra sdk mcp --stdio`.
- Speed up UTF-16 searches, checked type lookups and native development builds.
  Fix propagation of a borrowed `Result` directly into a function argument.

## 0.106.0-preview.8 — 2026-12-28

- **Breaking change.** Submodules now live under their owning libraries.
  The 39 import changes include `std/app/docs`, `std/io/loop`, `std/router/host`,
  `std/ffi/callback/mailbox` and `std/mobile/android/permissions`. HTTP/1,
  HTTP/2 and the TCP listener live under `std/net`. MongoDB wire formats live
  under `std/db/mongodb`. Export names and target availability are unchanged.
- The compiler, language server and [SDK examples](https://movpushmov.dev/teyra-language/en/sdk/)
  now use the same nested imports. The standard library has one canonical
  path per module. Update affected imports and re-exports in existing projects
  and run `teyra check`.
- Refresh the generated iOS input host and standard library target metadata.

For an installer-managed copy, run `teyra self-update` followed by
`teyra self-update --check`. The installed preview should be
`v0.106.0-preview.8`. Both Preview 7 and Preview 8 report the base compiler
version `0.106.0` with `teyra --version`.

## 0.106.0-preview.7 — 2026-12-28

This section covers changes since 0.106.0, including changes shipped in earlier
previews. The compiler still prints `0.106.0` with `--version`. For an
installer-managed copy, run `teyra self-update --check` to see which preview
is installed or available.

### Building and contributing

- Bootstrap the compiler and the release exporter from the pinned public seed.
  Follow the [contributor guide](CONTRIBUTING.md) for online and offline builds.
- Run pull request checks on hosted Linux, Windows and macOS machines.
- Verify SDK digests, native build paths and license notices during packaging.
  The packaged editor check waits for initialization and looks up a function
  in a real document before shutting down.

### Typed updates, forms and JSON projections

- Write to fields directly. Adjacent projected assignments on the same
  stored receiver publish one final snapshot. Each right-hand side sees
  earlier writes. A whole `.value` assignment replaces the record. Use
  `batch` to group multiple stores or updates separated by control flow.
- `transactionResult` discards staged reactive writes when its body returns
  `Err`. A failed nested operation restores the enclosing values. A successful
  one stays pending until the outer transaction commits. Writes outside the
  reactive graph, such as sending a request, cannot be rolled back.
- `std/forms` builds a single form from ordinary values, existing fields
  and reusable groups. A field has `.value`. A form has `.values` for
  reads and assignments, `.fields` for the controls and `.changes` for
  subscriptions. Use `group({ ... })` only when the data has a named group
  of related fields or needs a separate reset. Submission belongs to `form`.
- `setValues` patches selected fields. `setErrors` replaces external errors
  and preserves local validation. Use `trySetValues` and `trySetErrors`
  for checked writes. A rejected custom write rolls back the whole update.
  `reset(["code"])` restores only the listed fields. Use `tryReset` for
  the checked variant of either full or selective form reset.
- `fieldType<T>()` builds reusable normalizers and validators. Each call to
  `.create(initial)` owns a new field. `arrayField` and `arrayFieldBy`
  support ordered items and composite rows. `shapeField<T>()` tracks
  dynamic keys. Use `defineField(parts, read, write)` to expose a custom
  value backed by several typed fields. Editing one array element leaves
  the custom writers of unchanged sibling rows alone.
- Generic property getters resolve their concrete return type when used
  as arguments, including `labels.fill(labels.value)` on a dynamic shape.
  Tuple fields support a checked constant position in both directions,
  for example `layout.values.position[0] = 12;`. Existing array and
  record access rules also apply inside a tuple.
- Use `mapRecord` from `std/types` to transform each member of a typed
  record with its own return type. `zipRecord` matches members by key
  and rejects missing keys at compile time.
- In JSX, `TextInput`, `Checkbox` and `Slider` accept `field={...}`. Text
  editors retain selection and composition while mounted in a scope.
  Pass `{...field.bind()}` to a component that accepts `value` and
  `onChange`, or use `field.bind(controlledRating)` with an adapter.
  `useForm` and `kitForm` accept the same form. A separate `textForm`
  is no longer needed for new screens.

  ```te
  import { fieldType, form } from "std/forms";
  import {
      Checkbox,
      Column,
      Node,
      TextInput
  } from "std/ui";

  const required = fieldType<string>().validate(text => text == "" ? ["Required"] : []);
  const email = required.create("");

  const login = form({
      email,
      username: required.create(""),
      remember: false
  });

  fn Login(): Node {
      return (
          <Column>
              <TextInput field={email} label="Email" />
              <TextInput field={login.fields.username} label="Username" />
              <Checkbox field={login.fields.remember} label="Remember" />
          </Column>
      );
  }

  fn main() {
      login.values.email = "user@example.org";
      login.values.remember = true;
      login.setErrors({
          username: "Required"
      });
      login.reset(["username"]);
      const _ = Login();
  }
  ```

- `std/types` provides `FieldValues<T, V>` and `mapFields(record, mapper)`.
  The compiler checks a shared input type across public fields and emits
  direct accesses. Each field is passed by reference to the mapper.
- `std/schema.project<T>(&data)` reads a typed subset of a JSON object,
  allowing extra keys. `projectWithDefaults<T>(&data)` also uses declared
  primitive defaults on a mismatched JSON kind. Required fields, constraints,
  duplicate keys and numeric bounds remain checked. Use `fromJson<T>` when
  extra keys must be rejected.
- Use `const saved = state.saved ?? return;` to leave a void function when
  a value is null. Use `?? return other` for a return value. A failed
  `Result` can also exit a void function with `else return;`. Each form
  evaluates its input once. Copyable fields and borrowed records are read
  as snapshots. Unique owners and loans are never implicitly duplicated.
- Schema fields can use `@minCodeUnits` and `@maxCodeUnits` to match the
  UTF-16 length returned by `string.length`. The existing `@min` and `@max`
  still count Unicode scalars. Dynamic schemas support the corresponding
  `minCodeUnits` and `maxCodeUnits` methods. JSON Schema and OpenAPI expose
  these limits as `x-teyra-min-code-units` and `x-teyra-max-code-units`.
- The language server shows field names and types for inferred records,
  including imported editor groups and snapshots, while you type.
- Instrumented native builds compare their exact transformed program with
  the cached LLVM file. Large memory-check suites no longer need a second
  copy of that program in the cache recipe.

### Breaking changes

- `form(schema)` returns a typed record form. Use `login.values.email`
  for a property and `login.changes.subscribe(...)` for a subscription.
  `createForm` remains available for explicit adapters. Use `group` for
  fixed child fields and `shapeField` for dynamic keys instead of the
  former `createShapeField` alias. For a checked form reset, migrate
  `login.reset()?` to `login.tryReset()?`. Custom implementations of
  `FormControl` now expose their checked reset as `tryReset`.

- Import battery, device, network, permission and orientation APIs from
  `std/system/battery`, `std/system/device`, `std/system/network`,
  `std/system/permissions` and `std/system/screen_orientation`. A device
  reading has type `DeviceSnapshot`. Rooted file access lives in `std/fs/scope`.
- `std/id` exposes one URL-safe generator, `randomId()` or `randomId(size)`,
  with `RANDOM_ID_DEFAULT_SIZE`, `RANDOM_ID_MAX_SIZE` and `RANDOM_ID_ALPHABET`.

- A statement that drops a `Result` or a `std/tasks.Future` is a compile error.
  Propagate a failure with `?`, handle the result with `match`, or await or
  return the future. Write `const _ = expression;` only for an intentional
  discard. Discarding a future does not schedule its work.
- The compiler rejects provable integer overflow, division or remainder by
  zero, invalid shift counts and out-of-bounds array access. This includes
  constant arithmetic in a lazy global. Dynamic operands retain runtime checks.
- Dynamic-array `at` is now `Result<T, BoundsError>` instead of `T | null`.
  Negative indices still address from the end; misses report
  `BoundsErrorKind.NegativeIndex`/`PastEnd` with the original index and receiver
  length. The nullable `at` and the `tryAt` alias are removed, with no public
  `atOrNull` compatibility shim. Update callers to `?`, `Ok`/`Err`, or an
  explicit nullable form such as `items[i]` where a runtime trap is intended.
  A flow-proven in-bounds call still has expression type `T`; unproven calls
  stay `Result` and must be propagated or matched.
- Total dynamic-array destructuring `let [a, b]? = values` now binds each slot
  as `Result<T, BoundsError>` instead of `Result<T, string>`. The error carries
  the slot index, receiver length and `BoundsErrorKind.PastEnd`; this uses the
  same `std/collections` identity as `at`. See [the pattern fixtures](tests/fixtures/pattern_structures/).

### Language and compiler

- Infer open type arguments from a named function in a configuration record,
  including `query({ handler: lookup })`. Fixed parameters and results still
  have to match. The project budget now allows 65,536 closures and deferred
  cleanups while keeping the existing nesting limits.
- Native type ordering reuses common prefixes during merging. Large sets of
  generated names can share module paths without spending the comparison
  budget on those paths at every pass.
- Array spread converts each item to the target element type when widening
  a fixed or dynamic array. This preserves union tags and ownership when
  combining ordinary views with route groups.

- A read-only `match &panel.value.preview` evaluates a property once and
  retains the result through its selected arm. Mutable matches still
  require addressable storage.
- The formatter now wraps calls, handlers and conditionals containing JSX
  children, including expressions with generic tags and embedded comments.
- JSX conditional children stay lazy when the formatter groups a multiline
  element in parentheses, including nested and chained conditions.
- Large projects use the combined function, closure and field default
  budgets during reachability, reference checking and LLVM emission. The
  specialization registry accepts the same 65,536 functions as the body
  checker. The limit per generic function still applies.
- Mobile app libraries emit the ownership helpers their entry points need.
  Standalone objects keep their separate link ABI.
- Cyclic UI graphs reuse field checks within a single root validation.
  Ownership scans share completed record checks across repeated subtrees
  while preserving the nesting limit and checking later owned fields.
- Closures and deferred blocks start their own local body depth. Generated
  reactive JSX and live editing hooks no longer exhaust the caller's local
  budget. The combined traversal and active frame limits still apply.
- Contextual literals accept `{ id, name }` for known record types and
  `.Incoming` for enum variants. Use `{ ...user, name }` to move the base
  and override fields in source order. Clone a base you intend to keep.
- Destructure value parameters with `fn card({ name: label, lines = 1 }: Props)`.
  Only an omitted field selects its default. Explicit `null` remains a value.
- Iterate arrays with `for (const row of rows)` or
  `for (const [i, row] of rows.entries())`. The array stays borrowed for the loop.
- `await load(id)?` ties a direct async child to its caller and propagates errors.
  Awaiting a stored future observes it without transferring cancellation.
  `loadConfig() else defaults()` evaluates the fallback only for `Err`.
- Define project import prefixes with `"aliases": {"@shared": "./src/shared"}`.
  An exact file precedes a directory index. Completion, definitions, auto-imports
  and file moves use project aliases.

- Types may expose an owned property through a synchronous `get_name(self: &Self): T`
  and an optional `set_name(self: &Self, next: T): void`. Declared fields take
  precedence. Checked assignment supports fields, array elements and built-in
  compound operations. The receiver and indices run once in source order.
- `Store<T>` and `ModelState<T>` support `profile.value.name = next` in the active
  scope. `Signal<T>.value` is read-only. Property assignment follows the same
  fail-fast policy as `get()`. Use `set` or `update` to handle a rejected write.
  Reading a property produces a snapshot. References cannot escape it.
- Overload resolution can use the declared result of a visible, unambiguous
  instance method with no arguments, including a generic receiver. Array
  literals containing expressions retain their array shape during ranking.

- On macOS and Linux, repeated `teyra build --dev` invocations for the
  same project can reuse the last successfully published module graph,
  declarations and type identities. A worker keeps at most one published
  project for up to 96 requests or two idle minutes. On macOS, a normal
  memory pressure signal extends this to ten idle minutes. A warning
  retires the idle worker. Set `TEYRA_BUILD_WORKER_IDLE_MS` to shorten
  the limit or `TEYRA_BUILD_WORKER=off` for in-process builds.
  CI uses in-process builds unless explicitly enabled.
- Compatible edits recheck affected functions, closures, callers and
  initializers. Changes outside the verified dependency graph trigger a
  full check. The compiler verifies cached inputs while compiling the changed
  functions and prepares the next index while the linker runs. A failed link
  preserves the previous executable and its development cache.
- Development builds verify the physical components of shared import
  paths once per pass. Changes to spelling, directory traversal or
  symlink targets still invalidate an obsolete resolution. Development
  indexes store long ASCII names in one byte per code unit. The checked
  SDK format stays compatible.
- Native cleanup reads large records, arrays and tagged values directly from
  their storage. This avoids passing the entire aggregate by value at every
  return or error exit while preserving field order and the object ABI.
- On Apple Silicon Macs, native development builds with more than 4,096
  functions and at least eight partitions can use a matching local LLVM
  toolchain for faster IR lowering. Stack checks still run on the generated
  machine code. Set `TEYRA_DEV_LLVM=off` to use the usual driver.
- Native builds check stack frames and call paths before publishing artifacts.
  Recursive groups are charged once per member. Known callbacks contribute to
  the estimate. Additional recursion and dynamic calls rely on stack guards
  at runtime. The limits depend on the target and entry profile.
- On macOS and Linux, ordinary test programs with at least 16 KiB of retained
  local storage in a function use the split development backend to reduce
  machine spills. Release, memory-check and coverage profiles are unchanged.
- Hosted functions move temporary slots of 64 KiB or more to the heap and
  release them on return or coroutine cleanup. Targets without that allocator
  reject these slots. Generated code and register spills can still exceed the
  machine frame limit.
- Refutable structural patterns for dynamic and fixed arrays and declared
  records in `match` and `if let`: prefix array semantics, `...rest` bindings
  as fresh `T[]`, exact-empty `[]` plus prefix coverage, nested array/record
  patterns, by-value ownership and unreachable/non-exhaustive diagnostics
  requiring the missing lengths, `[...rest]` or `_`.
  Plain `let` stays irrefutable for tuples and fixed arrays; dynamic arrays
  use the total `let [a, b]? = values` form with per-slot
  `Result<T, BoundsError>`. Borrowed structural matches, record rest patterns,
  dynamic `Json` key checks and macro-template structural patterns remain
  cuts. The corresponding fixtures are under
  `tests/fixtures/pattern_structures`.
- Typed record keys: `KeyOf<T>`, `ValueOf<T>`, call-site-only
  `record.keys()/values()/entries()`, `for key in record|map`, and
  `record[key]` over literal key unions. Record views respect private-field
  visibility, stay chainable as ordinary arrays and emit no code when unused.
  Entries are a union of exact `{key, value}` pairs. Maps keep `K[]`, `V[]`,
  `MapEntry<K,V>[]`; `Json`, `Set`, arrays and `dyn` stay outside record
  iteration.
- Local destructuring declarations: tuple/fixed-array patterns (including
  nested and skipped positions) and record patterns with exact field/type
  checks, renames, subsets and duplicate diagnostics. Resource aggregates are
  consumed once; bound fields own independent values and skipped fields are
  released. Reference-bearing values and dynamic-array patterns are cut from
  this slice.
- Runtime array spread in array literals (`[...items, value]`). Spread sources
  are `Array<T>` or fixed arrays, are evaluated once at their position and are
  imported by cloning their elements, so the source remains available. Result
  type is always `Array<T>`. Record spread, tuple-literal spread, `for…of` and
  dynamic-array destructuring remain cuts.
- Supporting fixtures include
  `tests/fixtures/destructuring` and `tests/fixtures/array_spread`.
- Function parameters support trailing defaults, and calls accept named
  arguments (`fn serve(host: string, port: int = 8080)`,
  `serve(port: 9000, host: "0.0.0.0")`). Defaults are checked in the declaring
  module, compiled as private zero-argument initializers and evaluated once
  per call. Supplied arguments keep source evaluation order; omitted defaults
  run in parameter order. Overloads prefer candidates that need no default.
  Reference/default modes, duplicate/mixed/unknown names and missing required
  arguments have stable diagnostics.
- Compile-time asset imports: `import data from "./test.json" with { type: "json" };`
  plus `text` and `bytes`, with content-addressed embedding, bounded sizes,
  project-root confinement and no runtime path lookup. Freestanding profiles,
  URLs, globs and directory assets remain cut.
- Optional chaining and nullish coalescing: `receiver?.field`, `?.method()`,
  `?.[index]`, `??` and `??=` over explicit `T | null` unions, with
  single-evaluation codegen and narrowing. No `undefined` exists; optional
  callable calls and assignment through `?.` remain cut.

### Development and UI

- Choose dates and times in JSX with `DatePicker`, `TimePicker` and
  `DateTimePicker` from `std/ui/kit/date_picker`. The calendar supports
  month and year navigation, bounds and clearing the selection. The time
  wheels resolve local times in a specified zone and report daylight saving gaps.
- Use `onStartReached` and `onEndReached` on `Scroll` and virtual lists.
  `Scroll.preserveVisibleContent` anchors a row by its key. Save virtual
  list positions with `virtualListPositions()` in `std/ui/kit/virtual`.
  `std/ui/kit/timeline` supports paging in both directions.
- Set breakpoints and page insets with `ThemeLayout`. Read the current
  layout with `isCompactLayout()` and `pagePadding()`. Motion preferences
  follow the system by default.
- Bind screens with `routeView({ route, view })` and render a component created by
  `routesView({ routes, otherwise })`. The deepest active screen wins. Use
  `children` and `<Outlet />` for explicit nesting, `routeViewGroup` for a shared
  layout and `stackNavigator({ router, view: RoutesView })` for native navigation.
- Hover, completion and early inlay hints can use an unambiguous factory's
  declared record or function result before project checks finish. This also
  covers imported route bindings and components returned by `routesView`.
- Numeric JSX key slots accept string IDs. Use `uiKey(id)` to address the same
  control through focus and accessibility APIs. A component declaring a string
  prop named `key` still receives its original text.

- The CLI and editor format expressions inside JSX properties and children.
  Long labels wrap their opening tags without adding spaces to the label.
  Width checks include conditional arms, `else return`, and typed arrows.
- Use JSX fragments, conditional children, enum shorthand and typed prop
  spreads. Standalone controls get implicit keys. Pass stable keys for repeated
  instances, data-driven lists and controls addressed by the application.
- Style sheets support `px`, `em`, `rem`, `pill`, responsive `@media` rules
  and `@container` on rows and columns. Use `fill`, `fit` or percentages for
  row and column dimensions. Container rules cannot resize their own bounds.

- Mounted JSX tracks data read by individual control expressions and branches.
  A change to `profile.value.name` can update `<Text>{profile.value.name}</Text>`
  without rebuilding the screen. `Text` and `Button` accept a single label child.
  A conditional child such as `{open.value && <Menu />}` stops collecting reads
  when hidden. Unmounted markup still produces ordinary eager values.
- Editor completion and navigation follow typed properties, including simple
  generic factories and snapshots while a member access is being typed.
- Navigation uses callback arity and declared result types to select unique
  overloads before a full check. Member completion works after a trailing dot,
  including at end of file. Signatures show higher-kinded parameters and defaults.
- Capture a bounded, scope-local trace with `inspectReactivity`. Export it
  through `std/reactivity/inspector` and use **Teyra: Open Reactivity Trace**
  in VS Code to inspect causal paths. The recorder omits event payloads.
- Reuse named scenarios with mock effects and a virtual clock in headless
  tests and JSX previews via `std/reactivity/scenario` and `std/ui/preview`.

- `teyra run --dev` rebuilds and restarts on incompatible or oversized
  edits and on targets without live replacement. A restart resets process
  state. Compatible patches preserve state, and invalid edits keep the last
  working program running. Desktop patches are limited to 32 files, 256
  functions and 16 MiB of IR. A restart can still reuse verified objects
  for larger edits within the 128-file and 512-object relink limits.
- The UI renderer reuses immutable mounted views between frames. Nested
  scroll regions hand wheel events to their parent at a boundary. Scroll
  offsets follow the current router history entry, including distinct
  visits to the same URL. Back and Forward restore the corresponding offset.
  Reopening a screen keeps its position recent even without a scroll gesture.
  At 2,048 remembered positions the window evicts an offscreen control first.
- Shared transitions and layout animations ignore late frame timestamps.
- On iOS, active touches keep the display clock at the interactive rate.
  Redrawing a screen no longer restarts unchanged Core Animation transitions.
  Virtual lists and grids update their scroll offset without rebuilding the
  window while its mounted rows still cover the viewport.
- In vertical scrolls with `cullRows`, fixed-height rows lay out their
  contents on first display. Mixed layouts retain the right row boundaries
  below flexible siblings. iOS and Android reuse repeated measurements of
  short labels within a single draw.
- Motion, shared elements, transition boundaries, blur and gradient wrappers
  take ownership of their children without copying the wrapped screen.
- Router links retain their router and scope across repeated activations.
  The file picker clears its busy state on failure.

### Standard library

- Async WebSocket clients accept a GET `Request` with application headers, expose
  the HTTP status on rejected upgrades and support an idle read timeout.
  An HTTP/1 streaming handler can authorize a WebSocket session and hand it
  the connection with any bytes already buffered by the parser.

- Use `connectWebSocketAsync(url)` on desktop, iOS and Android. The same
  `receive()` and `received` / `startReceiving()` APIs support text,
  binary messages, cancellation, and reactive message pools. Provide
  subprotocols and limits when needed. For a private CA or a client
  identity use `connectWebSocketTlsAsync(url, options)`. Mobile hosts
  accept a certificate chain with a matching unencrypted PKCS#8 RSA or
  EC key. Rebuild the native shell once to include the SDK transport.
  Android's cleartext policy still applies to `ws://`.
- Async upgrades now tolerate fragmented HTTP headers up to the byte
  limit and deadline. WSS can use HTTP/1.1 when the server omits ALPN.
  Other negotiated protocols and unverified certificates are rejected.
- `std/net/messages` routes WebSocket and server-sent messages into
  reactive events. Create a pool with `messagePool([on("post", posts),
  when(m => m.event == "sync", refresh)])`. Attach it with
  `pool.listen(socket.received)` before `startReceiving()`, or pass a
  complete message to `pool.dispatch(message)`. JSON uses `type` and
  `data` by default. SSE uses its own event name and ID. All matching
  rules run in order unless `firstMatch` is enabled. Observe `failed`,
  `unmatched` and `binary` independently of application events.
- `std/schema.fromJson<T>` decodes an existing JSON value with the same
  type checks and error paths as `parse<T>`. A pool parses the input once
  and validates each matched payload against its destination type.
- `Event.filter` can now forward records containing owned fields to
  subscribers without taking ownership of the original event payload.
- `std/intl` adds `Intl.DateTimeFormat` for Gregorian dates and times and
  `Intl.RelativeTimeFormat` for integer intervals. Both support
  `formatToParts` and ship locale data for 80 locales. `std/time/local`
  provides the current zone and locale in each application scope.
- Use `currentPermission`, `requestPermission` and `cancelPermission` in
  `std/system/permissions`. Read contacts with `deviceContacts()` from
  `std/system/contacts/device`, export bytes with `exportDocumentBytes`
  from `std/system/documents/dialogs` and detect a push provider with
  `devicePushProvider()` from `std/notifications/push/device`.
- `std/storage/encrypted_cache` stores authenticated, encrypted entries
  bound to a secret and a domain. `std/cache/decoded` caches parsed
  values with limits on entry count and original text length.
- `std/query` adds `infiniteQuery` with scoped cancellation, debounced input,
  first-page hydration, cursor cycle detection and stable deduplication.
  Passing `true` as the second argument to `call` bypasses the delay.
  Repeated `next()` calls share pending work, even from a pending observer.
- `std/net/fetch` adds `createClient` for asynchronous, schema-checked JSON
  requests with per-request origin and token providers, custom transports
  and response decoders.
- `std/collections` adds `uniqueBy`, `mergeBy` and `associateBy`. Keyed merges
  keep the first occurrence in encounter order.

- Import signed mobile app sessions and downloads from `std/update` and
  the optional control tree from `std/ui/app_update`. Apps no longer need
  a sibling compiler checkout. Signing tools remain outside the client SDK.
- `std/reactivity` adds explicit and automatically tracked `reaction`,
  per-scope cancellation, `model`, `staticModel` and keyed collections.
  Null-payload events accept `emit()` in ordinary arrow callbacks.
- `std/i18n/reactive` connects existing message catalogs to reactive locales,
  placeholders and plural counts.

- On Apple Silicon, host builds resolve pinned macOS archives against
  the SDK deployment target after checking the compiler's effective
  minimum OS. Explicit targets still require an exact match. The Lottie
  module exports `prepareLottieWithAssets`. Rendering requires the verified
  ThorVG archive in the native dependency cache.
- Updated JSON access in GraphQL, coverage reports, Lottie and training
  utilities. WebSocket control messages preserve the distinction between
  an absent payload and an explicit JSON null.
- Split Vulkan dispatch-table initialization into smaller calls so it fits
  the native stack budget. The loader still rejects missing functions.

### Security

- Android `std/security/android_vault` stores bounded service/account tokens
  with a non-exportable Android Keystore AES-256-GCM key and an app-private
  SharedPreferences envelope (version + IV + ciphertext, alias authenticated as
  GCM AAD). Store uses a synchronous single-key commit, delete removes both the
  envelope and the per-identity key, and absent key/corrupt ciphertext return
  typed errors without a plaintext fallback. The key has no user-authentication
  requirement, so normal app start does not show BiometricPrompt; the provider
  floor is Android API 23. Pure limits/envelope tests run on macOS, the JNI
  adapter is source-checked and type-checked for an API 28 target, and
  physical-device Keystore/GCM execution remains an open gate.

### Mobile

- iOS `std/ui` host bridge: one native `UITextField` per visible `TextInput`
  key, with focus, insertion/deletion, selection, marked-text/preedit, Return
  and cleanup synchronized through `EventKind.Text`, `ReplaceSelection`,
  `Preedit`, `Focus`, `KeyDown`/`KeyUp` and `SetSelection`. Multiline native
  wrapping and physical-device/VoiceOver acceptance remain cuts.
- Android generated sources and probes no longer spell two propagation
  operators as `??`; the historical double-`?` form is now written `? ?` so
  it is not parsed as nullish coalescing. A create-generator regression test
  parses every generated Android `.te` source.
- `std/net.fetchHttps` and `std/net.eventStreamHttps` have checked iOS and
  Android transports. iOS uses the default-trust `NSURLSession`/`NSURLRequest`
  bridge with a bounded 30-second timeout, no redirects, no
  cookies/credential store/cache and the existing 32 MiB response limit.
  Android uses `HttpsURLConnection` through JNI on a process-lifetime managed-
  worker pool, with the default trust store, bounded timeouts and the same
  response/head limits. Event streams are parsed incrementally by the shared
  `_Events` parser through a bounded native chunk queue; status 200 and an
  exact `text/event-stream` content type are enforced, and cancellation closes
  the task or `HttpsURLConnection`. Neither platform falls back to plaintext or
  disables certificate validation. Cross-target compile evidence only; no
  simulator/device run.
### Backend application framework

- `std/app` plain and schema-first routes accept general `{name}` path
  parameters in any segment, including multiple parameters per route and a
  terminal `{id}`. Every parameter is a string by default; parameters match one
  non-empty segment and are percent-decoded with the same strict UTF-8 policy
  as query values. Static routes outrank parameter routes, duplicate shapes are
  rejected, and `Context.param` returns the decoded text. `Context.paramInt`
  and `Context.paramUuid` opt into strict integer/UUID validation and return a
  400 without echoing the supplied value. Typed `getPath`/`postPath`/... and
  path+query/full routes decode a `@derive(Schema)` `Params` record by field
  name; `string` and `int` fields are supported, `@tag("uuid")` marks a string
  as a canonical UUID, and missing, unknown, duplicate or mistyped fields are
  400s with JSON Pointers. The implicit terminal-`/{id}` integer route was
  removed, so `{id}` now matches any non-empty segment unless a handler or
  typed record asks for an integer. Typed path-only registration now covers
  `getPath`, `postPath`, `putPath`, `patchPath` and `deletePath` (plus `With`
  option variants), while path+query/full variants keep the same named-param
  decoding. OpenAPI emits string, integer and `format: uuid` path parameters.


### Durable chat and push

- `std/chat` adds a SQLite durable log with per-channel sequence, bounded
  retention, replay, named consumer cursors, pending recovery, duplicate
  suppression and exact dropped-range reporting. `ChatHub.pump` acknowledges
  applied frames; the Redis Pub/Sub adapter remains the low-latency path.
- `std/notifications/push/backend/sqlite` adds durable token revision history,
  an idempotent outbox with restart-safe retries, bounded redacted outcomes and
  dead letters, and explicit schema migrations. The existing routes and the
  in-memory test/profile stores keep their API.

## 0.106.0 — 2026-11-26

### Language and compiler

- A read-only `match &panel.value.preview` evaluates a property once and
  retains the result through its selected arm. Mutable matches still
  require addressable storage.
- The formatter now wraps calls, handlers and conditionals containing JSX
  children, including expressions with generic tags and embedded comments.
- JSX conditional children stay lazy when the formatter groups a multiline
  element in parentheses, including nested and chained conditions.
- Large projects use the combined function, closure and field default
  budgets during reachability, reference checking and LLVM emission. The
  specialization registry accepts the same 65,536 functions as the body
  checker. The limit per generic function still applies.
- Mobile app libraries emit the ownership helpers their entry points need.
  Standalone objects keep their separate link ABI.
- Cyclic UI graphs reuse field checks within a single root validation.
  Ownership scans share completed record checks across repeated subtrees
  while preserving the nesting limit and checking later owned fields.
- Closures and deferred blocks start their own local body depth. Generated
  reactive JSX and live editing hooks no longer exhaust the caller's local
  budget. The combined traversal and active frame limits still apply.
- Contextual literals accept `{ id, name }` for known record types and
  `.Incoming` for enum variants. Use `{ ...user, name }` to move the base
  and override fields in source order. Clone a base you intend to keep.
- Destructure value parameters with `fn card({ name: label, lines = 1 }: Props)`.
  Only an omitted field selects its default. Explicit `null` remains a value.
- Iterate arrays with `for (const row of rows)` or
  `for (const [i, row] of rows.entries())`. The array stays borrowed for the loop.
- `await load(id)?` ties a direct async child to its caller and propagates errors.
  Awaiting a stored future observes it without transferring cancellation.
  `loadConfig() else defaults()` evaluates the fallback only for `Err`.
- Define project import prefixes with `"aliases": {"@shared": "./src/shared"}`.
  An exact file precedes a directory index. Completion, definitions, auto-imports
  and file moves use project aliases.

- The language, compiler, CLI, environment variables, cache directories and
  generated catalogs are renamed from Veyra to Teyra. Source files use `.te`.

- Project cache (`--cache`, `TEYRA_CACHE=1`): successful whole-graph checks and
  test builds are cached by content. Receipt keys include the compiler build
  identity (SHA-256 of the running executable), so rebuilding the compiler
  invalidates stale receipts even without a version bump. Warm
  `check compiler/main.te` fell from ~289 s to 2.94 s.
- Parsed-module header index beside the receipt cache: warm
  `check compiler/main.te --cache` is 2.24 s versus the 2.94 s receipt-only
  baseline, with 503/503 module headers reused, no lexing or parsing, and no
  cold regression (238.3 s). The remaining warm time is the pure-Teyra SHA-256
  compiler identity (about 2.1 s for the 58 MiB executable); a fast native
  identity provider is the next slice. Opt-in, bounded, project-relative and
  fail-closed.
- `teyra check a.te b.te ... --jobs N`: independent entry files are checked in
  isolated compiler processes with ordered output; a 60-file corpus went from
  641.7 s at one worker to 87.0 s at 16 (7.37x), with byte-identical output.
- `teyra build --dev [--split-ir N]`: opt-in development profile (`-O2`, no
  debug metadata, 16-way IR split compiled concurrently). Cold compiler build
  fell from 611.5 s to 450.1 s; the default release path keeps `-O3 -g` and a
  single module. Whole-program checking remains serial, so incremental edits
  are still minutes, not seconds.
- `tools/conformance_all.sh --jobs N` runs the seven conformance suites in
  isolated workers: 52.36 s sequential to 10.70 s at 7 effective workers
  (4.89x), receipts byte-identical. `teyra test --file-jobs N` is opt-in for
  independent test files.

### Repository structure

- The standard library now uses its canonical nested layout: 547
  `std/<prefix>_<name>.te` files moved to `std/<domain>/<name>.te`. The `std`
  root fell from 887 to 340 files; facades, tests and flat public identities
  stay at the root. Catalog module identities are unchanged, and only relative
  imports that named the old files were rewritten.
- Compiler sources are grouped by domain: 376 `compiler/<prefix>_<name>.te`
  files moved under `semantic/`, `llvm/`, `native/`, `project/`, `reference/`,
  `macro/`, `schema/`, `ffi/`, `runtime/`, `standard/` and related directories.
  The compiler root fell from 426 to 50 entry-layer files (`main`, `cli`,
  `parser`, `lexer`, `ast`, `modules`, `source`, `target`, `diagnostics`,
  `formatter`, `resolve`, `token`, `cfg`, `unicode`). Relative imports,
  absolute references in tools and docs, and generator output paths were
  updated with the move. The grouped tree passes 526/526 conformance and a
  strict two-generation O3 fixed point (seed `f8549966…`, gen1 `d1ad940a…`,
  gen2 `23922a92…`, LLVM `57db542b…`, 6287 source files, inputs unchanged).

### Standard library and developer experience

- `std/auth/password` adds bounded Argon2id hashing and verification through
  the OpenSSL 3.2+ EVP_KDF `ARGON2ID` provider, including
  `$argon2id$v=19$m=...,t=...,p=...$<salt>$<hash>` encoding, strict PHC
  parsing, constant-time verification and a provider-unavailable failure path.
  Bounds are m 8..262144 KiB, t 1..16, p 1..16, m >= 8p and m*t <= 1,048,576
  KiB-passes. Argon2id is opt-in; `defaultPolicy()` remains scrypt. Scrypt and
  PBKDF2 behavior is unchanged.
- Backend API reference and playground (`std/app_docs`, `std/app_docs_assets`,
  `std/app_playground`, `App.docs`/`App.playground`): a self-contained,
  OpenAPI 3.1 `/docs` page with search, deep links, schema trees and cURL
  snippets, plus an explicitly enabled, development-only, loopback-first
  same-origin `/playground` with bounded execution and no external requests.
- GraphQL limits, persisted queries and playground (`std/graphql/limits`,
  `std/graphql/playground`, `std/graphql/playground_assets`): pre-execution
  depth/complexity/alias/directive/work bounds, a bounded SHA-256 persisted
  document store with production-only execution, opaque error masking and
  path-preserving execution errors, batch and subscription guards, an
  OpenTelemetry span seam, and a self-contained GraphiQL-style page with no
  external assets or secret persistence.
- GraphQL federation (`std/graphql/sdl`, `std/graphql/federation`): bounded SDL
  parsing for `@key` entity metadata, deterministic composition of two
  in-process subgraphs, `_service` and `_entities` execution through
  caller-provided resolvers, root-only planning with entity fetches, and
  representation/fetch/work limits. Cross-subgraph joins are rejected in this
  slice.
- Native compiler identity: CommonCrypto/OpenSSL/BCrypt SHA-256 with a
  known-answer self-test and pure-Teyra fallback; identity cost 22 ms instead
  of 2.37 s, warm compiler check 0.51 s with 505/505 parsed headers.
- External standard bundle: std-only changes reuse the compiler image
  (0 s rebuild, ~15 s bundle regeneration) while hermetic release binaries keep
  embedded data.
- `std/log`: pretty/JSON targets, themes, child loggers, request logger,
  source-framed errors, redaction and bounded fields.
- `std/data`: bounded CSV (RFC 4180), XML (no DTD/XXE), JSON5 and JSONPath.
- `std/hardware`: cached CPU feature detector (`CpuFeatures`) with sysctl/
  getauxval/CPUID detection and forced overrides.
- Fixed-array codegen: inline bounds checks and GEP instead of `vr_fixed_at`;
  SHA-256 9x, fixed-array kernels 15.3x.
- Dynamic-array codegen and immutable aggregate caching: `vr_arr_at` call sites
  9966 → 139, xxHash64 94x (3.53 GB/s), SHA-512 14.6x, CRC32 1.16x.
- Test-entry insertion preserves module-level globals: the generated test
  entry is appended to the file's real bytes instead of the source already
  extended with lowered global helpers, so `let`/`const` in a `*_test.te`
  file no longer produces a duplicate binding. A regression selftest covers a
  mutable global.
- `@derive(Schema)` covers fixed/sized and dynamic arrays plus nested records,
  including JSON Schema/OpenAPI emission and JSON codecs. Fixed-array codecs
  now emit element ownership helpers even without a dynamic-array sibling.
- `@derive(Schema)` field attributes: `@rename("wire")` changes JSON
  Schema/OpenAPI property names, codec keys and error pointers without touching
  native storage or ORM metadata; `@optional` controls required/presence
  semantics and rejects conflicting defaults. `Pick`/`Omit`/`Partial`/
  `Required` preserve the declared wire metadata.
- Schema tags, constraints and registry: `@tag` emits `x-teyra-tag`; numeric,
  text and dynamic-array bounds plus text `@pattern` validate in documents,
  typed codecs and `std/schema_value`; `SchemaId`/`SchemaRegistry` provide
  exact typed lookup without untyped casts. Fixed/sized arrays and protobuf
  tags remain cut.
- Nullable hidden-owner views: `borrows x: T | null` lowers to `&T | null`,
  supports views stored through caller holders, and keeps escape, owner-move
  and mutation rejection.
- Cross-function hidden-view summaries: view parameters and returns are checked
  against the caller's owner, with move/mutation/escape rejection across the
  call boundary. Generic/dynamic summaries and public `CycleGuard` remain cut.
- Exported `Result<T,E>` inference: a fully omitted exported result is accepted
  only when the body proves one concrete, stable payload; direct `Ok`/`Err`,
  generic/overloaded exports and reference/dynamic/callable payloads require an
  explicit annotation.
- Backtick template strings with `${expression}` interpolation, multiline
  text, escaped delimiters and one-allocation concatenation across hosted,
  freestanding and WASI runtimes. Records, arrays, handles, enums, `Result`
  and callables are rejected rather than implicitly stringified.
- Destructuring and runtime array spread: tuple/fixed-array/record binding
  patterns with nested patterns, skips, renames and mutability; `[...a, ...b]`
  evaluates sources left-to-right once and clones elements. Record spread,
  rest patterns, dynamic-array destructuring and `for…of` remain cut.
- Target parsing no longer invents deployment versions for bare macOS, iOS,
  Linux, Windows or Android triples; unknown versions stay `null` so API
  floors fail closed. Platform subsystem facades left the eager prelude
  (81 → 54 modules), removing unrelated native floors and bringing the heavy
  native SDK/JSX tests under the default 60 s timeout.
- CPU feature dispatch: `@target`/`@dispatch` compile a private accelerated
  variant plus a baseline fallback and select once through a feature-mask
  resolver. The first slice covers Apple arm64 CRC32C, forced/disabled feature
  hooks, checked signatures and native equivalence tests.
- Kernel MMIO: `Mmio<T>`/`Volatile<T>` now carry real unsigned register widths,
  bounds/alignment/writable/generation checks, read-only views, and rollback
  for partial maps. The x86_64 QEMU gate covers HPET and VGA registers plus
  fail-closed bounds, read-only, closed and window cases; DMA/SMP/interrupts
  remain absent.
- Hosted atomics: `std/mem/atomic.Atomic<T>` covers admitted bool and
  1/2/4/8-byte integer scalars with load/store orders, swap, fetch-add/sub,
  compare-exchange and fence. `Atomic<Shared<T>>`, floats, strings, records,
  `u128` and zero-width types stay rejected; atomic scalars are the only new
  Send+Sync values. SMP publication remains future work.

### Backend middleware and transport

- `std/web/cors`, `std/web/rate_limit`, `std/web/compression`,
  `std/web/cookies`, `std/web/negotiation`: bounded plugins for the backend app.
- `std/net/webtransport`: WebTransport client with SHA-256 certificate pinning,
  bidirectional streams and datagrams; live aioquic loopback. UDP port byte
  order, QUIC DATAGRAM marshalling and HTTP/3 body headers were fixed.
- Synchronous WebSocket client now accepts `wss://` on Windows, iOS and Android
  through the shared `_Transport` and RFC 6455 handshake/frame state. Windows
  uses the checked `OwnedByteStream` TLS client and also carries plain `ws://`
  over the same byte stream; its synchronous driver pumps the owner task
  scheduler plus the native WAIT idle service instead of POSIX `IoLoop`. TLS
  metadata requires a verified URL host, fixed HTTP/1.1 ALPN and a 32-byte peer
  digest; missing providers, certificate/hostname failures and expired
  deadlines fail closed with no plaintext fallback. iOS uses blocking CFStream
  TLS with system trust, explicit peer-name validation and socket deadlines on
  a background thread. Android uses a JNI `SSLSocket` with default trust,
  endpoint identification `HTTPS`, SNI and ALPN `http/1.1` on a non-main JNI
  thread. `connectWebSocketTls` remains exported on macOS, Linux and Windows;
  iOS and Android use platform default trust and do not expose custom CA or
  client-certificate options. Windows, iOS and Android have source-check
  evidence only; no device or Windows runtime was executed.
- Schema-first `App.*Json` routes, typed query/path parameters, resources and
  an in-process typed client.
- `std/console/progress`, `std/time/tz`, `std/time/format`,
  `std/security/otp`, `std/security/secret`, `std/cache`,
  `std/tasks/retry`, `std/resilience`, `std/hash/blake3`, `std/semver`,
  `std/diff`, `std/i18n`, `std/html/sanitize`, `std/text/highlight`.
- `std/fs/find_up`, `std/text/slug`, `std/html/entities`: canonicalized
  ancestor search, Unicode/ASCII slugging and bounded HTML named/numeric
  entity codecs.
- Mobile app shells: `teyra create --type ui --platforms ios,android` now emits
  an Xcode application target and a Gradle Android application around the
  existing mobile hosts. The generated iOS app includes a UIKit scene host, a
  std/ui renderer bridge (CoreText/CoreGraphics, clipping, safe areas, pointer
  input, accessibility elements), APNs registration and PushKit; Android
  includes the NativeActivity shell, generated UI codegen and Firebase
  Messaging registration. Simulator/source checks pass; physical-device
  packaging, signing and provider delivery remain external.

### Backend application framework

- **Breaking:** ordinary `App.listen`, `App.listenWith`, `App.listenOn`,
  `App.listenWithShutdown`, `App.listenOnWithShutdown` and `App.serve` now use
  the concurrent HTTP/1 listener instead of the sequential keep-alive loop.
  Every accepted connection runs in its own coroutine, so a stalled client no
  longer blocks another client. `ListenOptions` gains `maxConcurrent`
  (default 64), `readTimeoutMillis`/`writeTimeoutMillis` (default 30000) and
  `fullPolicy`; `maxConnections` keeps its batch meaning and maps to the
  concurrent `maxTotalConnections`. The owned listener has no `concurrent:
  false` compatibility switch. Graceful shutdown drains in-flight concurrent
  connections and force-closes remaining descriptors at the deadline.
  `App.listenConcurrent`/`listenOnConcurrent`/`serveConcurrent` remain for
  explicit `ConcurrentHttpOptions`/`ConcurrentHttpStats`, and the low-level
  sequential `TcpListener.serve*` methods are still available. macOS runtime
  tests pass; Linux and Windows are source-checked only.
- `std/app`: chainable application builder, groups, plugins, lifecycle hooks,
  `HttpError`, `dispatch` and `listen`; request handling no longer touches
  `IoLoop`, `Future` or `TcpListener`.
- Concurrent HTTP/WSS server: `App.listenConcurrent` and `serveConcurrentWith`
  handle multiple connections without blocking unrelated clients; App-level
  WSS reuses the TLS byte-stream and WebSocket upgrade paths. `std/chat` adds a
  bounded session hub with replay/resume, slow-client policy and an in-process
  or Redis Pub/Sub broker for multi-instance broadcast.
- `std/app_docs`: offline OpenAPI 3.1 reference page with search, deep links,
  schemas and cURL snippets (12.5 KiB gzip for 60 routes).
- `std/app_playground`: development-only, loopback-first same-origin request
  console with token/CSRF checks, route allowlist and body/timeout/rate limits.

### Coverage and compiler

- Native line/branch coverage: `--coverage` on test/build/run/debug, atomic
  per-process dumps and deterministic merged reports; uninstrumented IR is
  unchanged and the default `teyra test` overhead is about 4%.
- Inline dynamic `.length` and closure/coroutine element access; zero
  `vr_arr_len`/`vr_arr_at` call sites in generated code; literal fixed arrays
  become linker-static data (SHA-512 +35%).

### Backend operations and P0 utilities

- `std/web/static`, `std/web/multipart`, `std/web/sse`, `std/mime`: static
  files with ETag/Range, bounded multipart uploads and server-sent events.
- `std/db/otel`: opt-in database spans for Postgres, MySQL, SQLite, Redis and
  Mongo; durable GraphQL persisted queries in SQLite and Redis.
- `std/testing/property`, `snapshot`, `http`, `fake`, `coverage`: property
  testing with shrinking, snapshots, socket-free HTTP mocks, deterministic
  fakes and explicit coverage counters.
- `std/console/progress`, `std/data/dataframe`, `std/math/fft`,
  `std/media/image_transform`.

### P2 ecosystem

- `std/search`, `std/geo`, `std/data/avro`; `std/data/dataframe`,
  `std/math/fft`, `std/media/image_transform`; `std/net/mqtt`, `std/net/amqp`,
  `std/storage/azure_blob`; `std/net/ssh`, `std/net/sftp`, `std/net/ldap`;
  `std/jobs` with SQLite/Redis backends and a scheduler; WebTransport server
  with live Teyra/aioquic loopback.

### Data and numerics

- `std/math/decimal`, `std/math/bigint`, `std/math/stats`,
  `std/math/linalg`: fixed-point money math, arbitrary-precision integers,
  descriptive statistics and small dense linear algebra.
- `std/graphql/sdl` and `std/graphql/federation`: bounded SDL composition,
  `_service`/`_entities` and two-subgraph entity routing.
- `std/calls/lifecycle` and `std/calls/push`: cross-platform call lifecycle
  joining PushKit/CallKit, Android Telecom and desktop adapters with APNs/FCM
  call envelopes, replay/expiry, hold/resume and idempotent teardown.

### OpenTelemetry

- `std/app_otel`: server spans with semantic attributes, parent/ratio sampling,
  request metrics and a bounded Prometheus exposition handler; request-log
  correlation with trace/span ids.
- `std/observability/propagation`: strict W3C `traceparent`/`tracestate`/
  `baggage` parsing and injection; malformed ids fail closed.
- `std/app_otel_client`: opt-in libcurl client spans and trace-header
  injection; database wrappers remain per driver.
- APNs/FCM backend out-of-box slice: `std/notifications/push/backend` loads
  `.p8`/service-account or explicit env configuration into `SecretString`
  values, keeps a bounded token registry, exposes register/unregister/send
  routes, and drives APNs HTTP/2/FCM v1 delivery with retries, deduplication,
  classification and redacted outcomes. Durable stores and live provider
  credentials remain external.

### GraphQL

- `std/graphql/limits`: depth, complexity, alias, directive and work budgets;
  persisted queries with SHA-256 keys; error masking; subscription guard;
  bounded HTTP batch execution.
- `std/graphql/playground`: dev-only, loopback-first, token/CSRF-checked,
  self-contained GraphiQL-style page (12.9 KiB) with introspection.

### GPU

- One portable `std/gpu` API now selects real native providers: Metal, Vulkan
  (MoltenVK) and OpenGL on macOS; Vulkan/OpenGL on Linux; D3D12, Vulkan and
  OpenGL on Windows. `Require` fails closed when a backend is absent; `Auto`
  benchmarks feature-compatible providers; `Prefer` may fall back.
- Native evidence: Metal shim 300 checks, OpenGL harness 193 checks, Vulkan
  triangle/texture/compute via MoltenVK, 68 GPU tests including offscreen
  provider paths. D3D12 remains compile/availability-only on this host.

### Release and test reliability

- `release_manifest` and `package_release` keep strict text scanning and add a
  bounded Mach-O `N_SO`/`N_OSO` debug-map exception for compiler artifacts.
  Arbitrary absolute paths, unknown build entries and non-compiler debug maps
  still fail with `absolute-build-path`; the Windows drive rule no longer
  treats binary noise such as `L:/B` as a path.
- `native_sdk_test` 17/17 and `native_jsx_test` 18/18 pass under the default
  60 s limit with unique per-process temp roots. The SBOM test no longer
  hardcodes a historical-module count, and the target ABI test tracks the now
  buildable `x86_64-unknown-none` layout.

## 0.105.0 — 2026-11-24

### Language and compiler

- A read-only `match &panel.value.preview` evaluates a property once and
  retains the result through its selected arm. Mutable matches still
  require addressable storage.
- The formatter now wraps calls, handlers and conditionals containing JSX
  children, including expressions with generic tags and embedded comments.
- JSX conditional children stay lazy when the formatter groups a multiline
  element in parentheses, including nested and chained conditions.
- Large projects use the combined function, closure and field default
  budgets during reachability, reference checking and LLVM emission. The
  specialization registry accepts the same 65,536 functions as the body
  checker. The limit per generic function still applies.
- Mobile app libraries emit the ownership helpers their entry points need.
  Standalone objects keep their separate link ABI.
- Cyclic UI graphs reuse field checks within a single root validation.
  Ownership scans share completed record checks across repeated subtrees
  while preserving the nesting limit and checking later owned fields.
- Closures and deferred blocks start their own local body depth. Generated
  reactive JSX and live editing hooks no longer exhaust the caller's local
  budget. The combined traversal and active frame limits still apply.
- Contextual literals accept `{ id, name }` for known record types and
  `.Incoming` for enum variants. Use `{ ...user, name }` to move the base
  and override fields in source order. Clone a base you intend to keep.
- Destructure value parameters with `fn card({ name: label, lines = 1 }: Props)`.
  Only an omitted field selects its default. Explicit `null` remains a value.
- Iterate arrays with `for (const row of rows)` or
  `for (const [i, row] of rows.entries())`. The array stays borrowed for the loop.
- `await load(id)?` ties a direct async child to its caller and propagates errors.
  Awaiting a stored future observes it without transferring cancellation.
  `loadConfig() else defaults()` evaluates the fallback only for `Err`.
- Define project import prefixes with `"aliases": {"@shared": "./src/shared"}`.
  An exact file precedes a directory index. Completion, definitions, auto-imports
  and file moves use project aliases.

- Minimal-annotation type inference, slice 1: local `let`/`const`, property and
  enum access, lambdas from expected callable types, struct literals and generic
  constructors from context, generic call arguments, private non-`void` result
  inference, and same-module recursive/mutual fixpoint results. Exported
  non-`void` results, parameters, ownership modes and `dyn` boundaries remain
  explicit.
- `@derive(Schema)` for `struct`, `entity` and `enum`, with `schemaOf<T>()`,
  JSON Schema 2020-12, OpenAPI 3.1 component fragments, JSON codecs, shallow
  `partial()` documents and a private-field omission policy.
- Linked i686 kernel images now boot under QEMU: Platform `write`/`exit`/`halt`,
  freestanding build/emit-ir gates, a W^X-ready linker profile, and verified
  serial/exit behaviour (`85` boot, `141` panic). MMIO, DMA, SMP, interrupts,
  paging and user mode remain future slices.
- Two-generation self-host fixed point at the LLVM level; compiler IR is
  byte-identical across generations for the same source snapshot.
- The compiler's eager standard-module allowlist cuts a tiny `check` from about
  21 s / 1.15 GB to about 3.8 s / 289 MB.

### Standard library

- Console: term, table, CLI, line editor, prompt model and an in-memory TUI.
- Data: TOML, INI, YAML, CBOR, MessagePack, Arrow, safetensors, BPE tokenizers,
  and a canonical `std/data` facade.
- Crypto: ChaCha20-Poly1305, HKDF, SHA-512/SHA-384, Ed25519, a canonical
  `std/crypto` facade, OpenSSL-backed RSA/ECDSA verification, AES-GCM,
  scrypt/PBKDF2 password hashing, and a bounded OpenSSL loader. Pure crypto is
  labelled reference code, not an audited provider.
- Auth: JWT (HS256/RS256/RS384/RS512/ES256/ES384/ES512/EdDSA), OAuth 2.0,
  OIDC discovery/JWKS/ID tokens, password hashing, server-side sessions and
  WebAuthn assertion verification.
- Mail: MIME, SMTP model, message/EML, policy evaluation, DKIM signing and
  verification, IMAP and POP3 client models, and an in-process SMTP sink.
- Networking and web: HTTP/1.1, HTTP/2, WebSocket, fetch, TLS, UDP, proxy models,
  routing, server CRUD helpers, sessions, templates, CSRF/security middleware,
  GraphQL/RPC/gRPC facades and JSON-RPC 2.0.
- Storage: S3 SigV4, Cloudflare R2, KV, cache, object abstraction and ranged
  reads.
- Compression and archives: gzip, zstd, LZ4, Brotli, raw zlib and ZIP.
- Observability: log, metrics, trace, OTel model, OTLP/HTTP and Sentry
  exporters.
- Security: redacted secrets, best-effort zeroization, deny-by-default
  permissions and a policy engine.
- UI and game: semantic accessibility/theme packages and an SDL3-backed game
  slice (window, input, audio, 2D render, math, ECS).
- Bounded `std/io/buffer` buffer, cursor and writer primitives.

### Tooling and release

- Relocatable, unsigned compiler install bundle with deterministic staging,
  verification, tamper detection and safe uninstall.
- Single compiler version source in `compiler/version.te`; `--version`, the
  usage banner, the LLVM `DICompileUnit` producer, the ownership graph
  generator and release tests derive from it. A drift test fails when a second
  literal appears.
- Reproducible `.tar.gz` packaging with sorted file and directory entries,
  fixed mtime/uid/gid/mode, relative archive paths and a name-free gzip header;
  two packaging runs over identical inputs are byte-identical.
- Artifact leakage gate with typed findings for absolute home/build paths,
  private key material and credential-looking tokens. Packaging and manifest
  generation fail closed, and planted leaks are covered by tests.
- All 526 conformance cases pass on a generation-3 compiler built from the
  746-module tree.
- Deterministic std gap audit (`tools/std_gap_audit.py`) and refreshed
  full-language/status documents.

### Known limits

- 30 canonical paths remain absent. Most are vendor-blocked (HTTP/3, QUIC,
  WebTransport, Parquet, DuckDB, llama/ONNX, ncurses/notcurses/termbox2,
  raylib, libcurl, libgit2) or large subsystems (mem allocators, tasks
  internals, system/linux, GCS, NATS/Kafka, FTP).
- Heap `Owned<T>`, hidden-owner borrows and a public `CycleGuard` are not
  implemented.
- Kernel SMP, MMIO, DMA, interrupts and user mode are not implemented.
- Release signing, notarization, a complete SBOM and reproducible signed
  archives are not closed.
- OpenSSL, zlib, zstd, LZ4, Brotli and SDL3 are optional platform providers;
  missing providers fail closed with typed availability errors.
