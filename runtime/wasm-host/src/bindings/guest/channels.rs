//! A nonblocking read/write may leave a pointer in the canonical ABI. Resolve
//! or synchronously cancel a blocked copy *before* releasing the scratch area.
//! Even after cancellation, one item can have been transferred.
use super::*;
use wit_parser::{FutureIntrinsic, StreamIntrinsic};

// The reference mangler numbers *occurrences* (including repeats) in
// depth-first order. Bound the expanded walk before it allocates a Vec.
// Counting only distinct definitions misses repeated list/record aliases.
fn check_walk(
    r: &Resolve,
    ty: Type,
    remaining: &mut usize,
    depth: usize,
    in_payload: bool,
    payload_text: &mut bool,
) -> Result<()> {
    ensure!(
        depth <= 48 && *remaining > 0,
        "WIT channel type expansion exceeds the binding limit"
    );
    *remaining -= 1;
    *payload_text |= in_payload && ty == Type::String;
    let Type::Id(id) = ty else { return Ok(()) };
    let in_payload = in_payload || matches!(r.types[id].kind, Kind::Future(_) | Kind::Stream(_));
    let mut visit =
        |nested: Type| check_walk(r, nested, remaining, depth + 1, in_payload, payload_text);
    match &r.types[id].kind {
        Kind::Record(d) => d.fields.iter().try_for_each(|f| visit(f.ty)),
        Kind::Tuple(d) => d.types.iter().copied().try_for_each(visit),
        Kind::Variant(d) => d.cases.iter().filter_map(|c| c.ty).try_for_each(visit),
        Kind::Type(t) | Kind::Option(t) | Kind::List(t) | Kind::FixedLengthList(t, _) => visit(*t),
        Kind::Map(k, v) => {
            visit(*k)?;
            visit(*v)
        }
        Kind::Result(p) => p.ok.into_iter().chain(p.err).try_for_each(visit),
        Kind::Future(t) | Kind::Stream(t) => t.iter().copied().try_for_each(visit),
        _ => Ok(()),
    }
}

impl Guest<'_> {
    pub(super) fn channels(
        &mut self,
        func: &Function,
        interface: Option<&WorldKey>,
        exported: bool,
    ) -> Result<()> {
        if !func.parameter_and_result_types().any(|t| self.ty(t).own) {
            return Ok(());
        }
        let mut budget = 16384;
        let mut payload_text = false;
        for ty in func.parameter_and_result_types() {
            check_walk(self.r, ty, &mut budget, 0, false, &mut payload_text)?;
        }
        // wit-component 0.264 looks up a root stream/future intrinsic by
        // its mangled name, so its string encoding falls back to UTF-8.
        // Use one encoding for the whole world, including interfaces and
        // ordinary calls sharing the same recursively encoded payload.
        if interface.is_none() && payload_text {
            self.encoding = StringEncoding::UTF8;
        }
        for id in func.find_futures_and_streams(self.r) {
            if !self.channels.insert(id) {
                continue;
            }
            let (stream, payload) = match self.r.types[id].kind {
                Kind::Stream(t) => (true, t),
                Kind::Future(t) => (false, t),
                _ => bail!("invalid WIT channel"),
            };
            if self.channels.len() == 1 {
                self.wait_helpers()?;
            }
            let prefix = format!("pipe{}", self.channels.len());
            let io = if stream {
                "handle: u32, p: u32, count: u32"
            } else {
                "handle: u32, p: u32"
            };
            macro_rules! binding {
                ($op:ident, $async:expr, $args:expr, $ret:expr) => {{
                    let intrinsic = if stream {
                        WasmImport::StreamIntrinsic {
                            interface,
                            func,
                            ty: Some(id),
                            intrinsic: StreamIntrinsic::$op,
                            exported,
                            async_: $async,
                        }
                    } else {
                        WasmImport::FutureIntrinsic {
                            interface,
                            func,
                            ty: Some(id),
                            intrinsic: FutureIntrinsic::$op,
                            exported,
                            async_: $async,
                        }
                    };
                    let (module, field) = self.r.wasm_import_name(ABI, intrinsic);
                    let raw = format!("{prefix}{}", stringify!($op));
                    self.imported(&raw, &module, &field)?;
                    let line = format!(
                        "import native fn _{raw}({}): {} from \"wasm/teyra.wit\" as \"{raw}\";\n",
                        $args, $ret
                    );
                    self.g.reserve(line.len())?;
                    self.foreign.push_str(&line);
                }};
            }
            binding!(New, false, "", "u64");
            binding!(Read, true, io, "u32");
            binding!(Write, true, io, "u32");
            binding!(CancelRead, false, "handle: u32", "u32");
            binding!(CancelWrite, false, "handle: u32", "u32");
            binding!(DropReadable, false, "handle: u32", "void");
            binding!(DropWritable, false, "handle: u32", "void");
            self.channel_api(id, &prefix, stream, payload)?;
        }
        Ok(())
    }

    // waitable-set.wait suspends the current guest invocation, keeping its
    // stack alive. Only an async export can block. Poll-only programs retain
    // no references to these intrinsics after dead code elimination.
    pub(super) fn wait_helpers(&mut self) -> Result<()> {
        if self.waits {
            return Ok(());
        }
        self.waits = true;
        if self.drives_tasks {
            self.imported("channelPoll", "$root", "[waitable-set-poll]")?;
        }
        for (name, intrinsic, args, ret) in [
            ("channelNewSet", "[waitable-set-new]", "", "u32"),
            (
                "channelWait",
                "[waitable-set-wait]",
                "setId: u32, at: u32",
                "u32",
            ),
            (
                "channelJoin",
                "[waitable-join]",
                "handle: u32, setId: u32",
                "void",
            ),
            (
                "channelDropSet",
                "[waitable-set-drop]",
                "setId: u32",
                "void",
            ),
        ] {
            self.imported(name, "$root", intrinsic)?;
            let decl = format!(
                "import native fn _{name}({args}): {ret} from \"wasm/teyra.wit\" as \"{name}\";\n"
            );
            self.g.reserve(decl.len())?;
            self.foreign.push_str(&decl);
        }
        self.block(
            r#"fn _waitForChannel(handle: u32, expected: u32): u32 {
    const event = _allocate(8);
    const setId = unsafe _channelNewSet();
    unsafe _channelJoin(handle, setId);
    const kind = unsafe _channelWait(setId, event);
    unsafe _channelJoin(handle, u32(0));
    unsafe _channelDropSet(setId);
    if kind == 6 { return u32(4294967295); }
    if kind != expected || _load32(event) != handle { _invalid(); }
    return _load32(event + 4);
}

"#,
        )
    }

    fn channel_api(
        &mut self,
        id: TypeId,
        raw: &str,
        stream: bool,
        payload: Option<Type>,
    ) -> Result<()> {
        let reader = self.ty(Type::Id(id)).text.clone();
        let writer = self.g.names.take(format!("{reader}Writer"));
        let pair = self.g.names.take(format!("{reader}Pair"));
        let read = self.g.names.take(format!("{reader}Read"));
        let write = self.g.names.take(format!("{reader}Write"));
        let mut size = 0;
        let mut parameter = String::new();
        let mut item = String::new();
        let mut received = String::new();
        let mut load = String::new();
        let mut store = String::new();
        let mut retry = String::new();
        let mut retained = "";
        if let Some(t) = payload {
            size = self.layout(t)?;
            let ty = self.ty(t);
            let stem = &ty.stem;
            item = format!("({})", ty.text);
            parameter = format!(", value: {}", ty.param());
            load = format!("        const value = _get{stem}(p);\n");
            store = format!("    _put{stem}(p, value);\n");
            received = "(value)".into();
            if ty.own {
                retry = item.clone();
                retained = "(value)";
            }
        }
        let count = if stream { ", u32(1)" } else { "" };
        let transferred = if stream {
            "code >> 4 == 1"
        } else {
            "code == 0"
        };
        let mut final_item = String::new();
        let mut final_send = String::new();
        let mut final_read = String::new();
        let mut final_write = String::new();
        if stream {
            final_item = format!(", Last{item}");
            final_send = ", Last".into();
            final_read =
                format!("        if (code & 15) == 1 {{ return {read}.Last{received}; }}\n");
            final_write = format!("        if (code & 15) == 1 {{ return {write}.Last; }}\n");
        }
        let read_status = |hit: &str, miss: &str| {
            format!(
                r#"    if {transferred} {{
{load}{hit}{final_read}        return {read}.Value{received};
    }}
{miss}    if code == 1 {{ return {read}.Closed; }}
    return {read}.Pending;"#
            )
        };
        let sync_read = read_status("        _rewind(saved);\n", "    _rewind(saved);\n");
        let write_result = |restore: &str| {
            format!(
                r#"    if {transferred} {{
{final_write}        return {write}.Sent;
    }}
{restore}    if code == 1 {{ return {write}.Closed{retained}; }}
    return {write}.Pending{retained};"#
            )
        };
        // Lowering moves a tracked owner out of the async import's cached
        // result. A failed send returns fresh ownership of the wire value.
        let restore = payload
            .filter(|t| self.ty(*t).own)
            .map(|t| format!("    const value = _get{}(p);\n", self.ty(t).stem))
            .unwrap_or_default();
        let write_status = write_result(&restore);
        self.block(&format!(
            r#"export struct {writer} {{
    private handle: u32;
}}

export struct {pair} {{
    private readable: u32;
    private writable: u32;
    private hasReader: bool;
    private hasWriter: bool;
}}

export enum {read} {{
    Pending,
    Value{item}{final_item},
    Closed
}}

export enum {write} {{
    Pending{retry},
    Sent{final_send},
    Closed{retry}
}}

fn _{raw}WriteStatus(code: u32, p: u32): {write} {{
{write_status}
}}

export fn {reader}.pipe(): {pair} {{
    const handles = unsafe _{raw}New();
    return new {pair} {{
        readable: u32(handles & 4294967295),
        writable: u32(handles >> 32),
        hasReader: true,
        hasWriter: true
    }};
}}

export fn {pair}.takeReader(self: &mut Self): {reader} {{
    if !self.hasReader {{ _invalid(); }}
    self.hasReader = false;
    return new {reader} {{ handle: self.readable }};
}}

export fn {pair}.takeWriter(self: &mut Self): {writer} {{
    if !self.hasWriter {{ _invalid(); }}
    self.hasWriter = false;
    return new {writer} {{ handle: self.writable }};
}}

"#
        ))?;
        for wait in [false, true] {
            let (read_method, write_method) = if wait {
                ("read", "write")
            } else {
                ("poll", "tryWrite")
            };
            let suspend = |ordinal| {
                if wait {
                    format!(
                        "    if code == 4294967295 {{ code = _waitForChannel(handle, u32({ordinal})); }}\n"
                    )
                } else {
                    String::new()
                }
            };
            let wait_read = suspend(if stream { 2 } else { 4 });
            let wait_write = suspend(if stream { 3 } else { 5 });
            self.block(&format!(
                r#"export fn {reader}.{read_method}(self: &Self): {read} {{
    const saved = _mark();
    const p = _allocate({size});
    const handle = _peek{reader}(self);
    let code = unsafe _{raw}Read(handle, p{count});
{wait_read}    if code == 4294967295 {{ code = unsafe _{raw}CancelRead(handle); }}
{sync_read}
}}

export fn {writer}.{write_method}(self: &Self{parameter}): {write} {{
    const saved = _mark();
    const p = _allocate({size});
{store}    const handle = self.handle;
    let code = unsafe _{raw}Write(handle, p{count});
{wait_write}    if code == 4294967295 {{ code = unsafe _{raw}CancelWrite(handle); }}
    const reply = _{raw}WriteStatus(code, p);
    _rewind(saved);
    return reply;
}}

"#
            ))?;
        }
        self.block(&format!(
            r#"export fn {reader}.release(self: &move Self): void => unsafe _{raw}DropReadable(_take{reader}(self));
export fn {writer}.close(self: &move Self): void => unsafe _{raw}DropWritable(self.handle);

"#
        ))?;
        if !self.drives_tasks {
            return Ok(());
        }
        let read_done = self.g.names.take(format!("{read}Done"));
        let keeps = self.keep_payload(payload, "p");
        let write_done = self.g.names.take(format!("{write}Done"));
        let async_read = read_status("", "");
        let read_kind = if stream { 2 } else { 4 };
        let write_kind = if stream { 3 } else { 5 };
        let mut async_arg = String::new();
        let async_value = if payload.is_some() { ", value" } else { "" };
        if let Some(t) = payload {
            async_arg = format!(", value: {}", self.ty(t).text);
        }
        self.block(&format!(
            r#"export struct {read_done} {{ private ticket: u64; status: {read}; }}
export struct {write_done} {{ private ticket: u64; status: {write}; }}

fn _{raw}ReadStatus(code: u32, p: u32): {read} {{
{async_read}
}}

"#
        ))?;
        if let Some(t) = payload.filter(|t| self.ty(*t).own) {
            // Retain the encoded item until the completion is taken. A
            // cancellation can win before scheduling, during a blocked copy
            // or after delivery. Only the side owning the item may drop it.
            let stem = &self.ty(t).stem;
            self.block(&format!(
                r#"fn _{raw}AbandonRead(handle: u32, p: u32, status: u32) {{
    let code = status;
    if _guestRemove(_guestLoop().require(), handle) != null {{ code = unsafe _{raw}CancelRead(handle); }}
    if {transferred} {{ _discard{stem}(p); }}
    unsafe _{raw}DropReadable(handle);
}}

fn _{raw}AbandonWrite(handle: u32, p: u32, status: u32) {{
    let code = status;
    if _guestRemove(_guestLoop().require(), handle) != null {{ code = unsafe _{raw}CancelWrite(handle); }}
    if !({transferred}) {{ _discard{stem}(p); }}
    unsafe _{raw}DropWritable(handle);
}}

export fn {reader}.readAsync(self: &move Self): _GuestFuture<{read_done}> {{
    const base = _mark();
    const p = _allocate({size});
    const drop = (h: u32, status: u32) => {{ _{raw}AbandonRead(h, p, status); }};
    const handle = _take{reader}(self);
    return _guestWatch(handle, drop, _{raw}ReadAsync(handle, p), true, base, {keeps});
}}

async fn _{raw}ReadAsync(handle: u32, p: u32): {read_done} {{
    let code = unsafe _{raw}Read(handle, p{count});
    if code == 4294967295 {{
        code = await _guestPark(_guestLoop().require(), handle, u32({read_kind}));
    }}
    return new {read_done} {{ ticket: _guestDelivered(code), status: _{raw}ReadStatus(code, p) }};
}}

export fn {writer}.writeAsync(self: &move Self{async_arg}): _GuestFuture<{write_done}> {{
    const base = _mark();
    const p = _allocate({size});
{store}    const drop = (h: u32, status: u32) => {{ _{raw}AbandonWrite(h, p, status); }};
    return _guestWatch(self.handle, drop, _{raw}WriteAsync(self.handle, p), true, base, _guestNoRefs);
}}

async fn _{raw}WriteAsync(handle: u32, p: u32): {write_done} {{
    let code = unsafe _{raw}Write(handle, p{count});
    if code == 4294967295 {{
        code = await _guestPark(_guestLoop().require(), handle, u32({write_kind}));
    }}
    return new {write_done} {{ ticket: _guestDelivered(code), status: _{raw}WriteStatus(code, p) }};
}}

"#
            ))?;
        } else {
            self.block(&format!(
                r#"fn _{raw}AbandonRead(handle: u32, status: u32) {{
    if _guestRemove(_guestLoop().require(), handle) != null {{ unsafe _{raw}CancelRead(handle); }}
    unsafe _{raw}DropReadable(handle);
}}

fn _{raw}AbandonWrite(handle: u32, status: u32) {{
    if _guestRemove(_guestLoop().require(), handle) != null {{ unsafe _{raw}CancelWrite(handle); }}
    unsafe _{raw}DropWritable(handle);
}}

export fn {reader}.readAsync(self: &move Self): _GuestFuture<{read_done}> {{
    const handle = _take{reader}(self);
    return _guestWatch(handle, _{raw}AbandonRead, _{raw}ReadAsync(handle), false, u32(0), _guestNoRefs);
}}

async fn _{raw}ReadAsync(handle: u32): {read_done} {{
    const base = _mark();
    const p = _allocate({size});
    const loopState = _guestAcquire(base, {keeps});
    defer {{ _guestRelease(loopState); }}
    let code = unsafe _{raw}Read(handle, p{count});
    if code == 4294967295 {{
        code = await _guestPark(loopState, handle, u32({read_kind}));
    }}
    return new {read_done} {{ ticket: _guestDelivered(code), status: _{raw}ReadStatus(code, p) }};
}}

export fn {writer}.writeAsync(self: &move Self{async_arg}): _GuestFuture<{write_done}> {{
    return _guestWatch(self.handle, _{raw}AbandonWrite, _{raw}WriteAsync(self.handle{async_value}), false, u32(0), _guestNoRefs);
}}

async fn _{raw}WriteAsync(handle: u32{async_arg}): {write_done} {{
    const base = _mark();
    const p = _allocate({size});
{store}    const loopState = _guestAcquire(base, _guestNoRefs);
    defer {{ _guestRelease(loopState); }}
    let code = unsafe _{raw}Write(handle, p{count});
    if code == 4294967295 {{
        code = await _guestPark(loopState, handle, u32({write_kind}));
    }}
    return new {write_done} {{ ticket: _guestDelivered(code), status: _{raw}WriteStatus(code, p) }};
}}

"#
            ))?;
        }
        self.block(&format!(
            r#"export fn {read_done}.takeReader(self: &move Self): {reader} => new {reader} {{ handle: _guestTake(self.ticket) }};
export fn {write_done}.takeWriter(self: &move Self): {writer} => new {writer} {{ handle: _guestTake(self.ticket) }};
export fn {read_done}.release(self: &move Self): {read} {{
    unsafe _{raw}DropReadable(_guestTake(self.ticket));
    return _guestClone(self.status);
}}
export fn {write_done}.close(self: &move Self): {write} {{
    unsafe _{raw}DropWritable(_guestTake(self.ticket));
    return _guestClone(self.status);
}}

"#
        ))
    }
}
