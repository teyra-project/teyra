//! Optional Wasm host for std/interop/wasm/runtime. Nothing is installed into
//! the Teyra processes that don't explicitly load this shared library.
#![deny(unsafe_op_in_unsafe_fn)]

mod bindings;
mod channel;
mod component;
mod compose;
mod core;
pub mod invocation;
mod limits;
mod live;
mod resources;
mod structured;
mod tasks;
mod values;
mod wit;

#[cfg(test)]
mod tests;
use limits::{Budget, MAX_CALLBACK, MAX_MODULES, MAX_REQUEST, MAX_TRANSFER, number};
use serde_json::{Value as Json, json};
use std::{
    collections::{BTreeSet, HashMap},
    panic::{AssertUnwindSafe, catch_unwind},
    ptr, slice,
    sync::Mutex,
};
use wasmtime::{Config, Engine, Result, Store, bail, ensure, format_err};

/// A synchronous, non-retained callback. Both buffers are owned by this
/// library and valid only until the callback returns. A negative length
/// reports an UTF-8 error. Guest addresses never enter this interface.
type Callback = unsafe extern "C" fn(*const u8, u64, *mut u8, u64) -> i32;

pub struct Provider(Mutex<Option<Host>>);

struct Host {
    store: Store<Budget>,
    engine: Engine,
    core: HashMap<String, wasmtime::Instance>,
    components: HashMap<String, wasmtime::component::Instance>,
    names: HashMap<String, live::names::Names>,
    sync_exports: HashMap<String, Imports>,
    owners: live::owners::Owners,
    fuel: u64,
    code_left: usize,
}

enum Reply {
    Json(Json),
    Bytes(Vec<u8>),
}

type Imports = BTreeSet<(String, String)>;

fn field<'a>(request: &'a Json, key: &str) -> Result<&'a str> {
    let name = request
        .get(key)
        .and_then(Json::as_str)
        .ok_or_else(|| format_err!("missing {key}"))?;
    ensure!(
        !name.is_empty() && name.len() <= 4096 && !name.contains('\0'),
        "invalid {key}"
    );
    Ok(name)
}

fn imports(request: &Json) -> Result<Imports> {
    let mut bindings = Imports::new();
    if let Some(report) = request.get("imports") {
        let list = report
            .as_array()
            .ok_or_else(|| format_err!("expected a list of host imports"))?;
        ensure!(list.len() <= 512, "too many host imports");
        for item in list {
            let interface = item["interface"].as_str().unwrap_or_default();
            ensure!(
                interface.len() <= 4096 && !interface.contains('\0'),
                "invalid import namespace"
            );
            let name = field(item, "name")?;
            ensure!(
                bindings.insert((interface.into(), name.into())),
                "duplicate host import"
            );
        }
    }
    Ok(bindings)
}

fn callback(data: &mut Budget, interface: &str, name: &str, args: Vec<Json>) -> Result<Vec<Json>> {
    let invoke = data
        .callback
        .ok_or_else(|| format_err!("no host callback in this call"))?;
    ensure!(data.calls_left > 0, "host callback budget exhausted");
    data.calls_left -= 1;
    let input = serde_json::to_vec(&json!({"interface":interface, "name":name, "arguments":args}))
        .map_err(|e| format_err!("{e}"))?;
    ensure!(
        input.len() <= MAX_CALLBACK,
        "callback arguments exceed budget"
    );
    let mut output = vec![0; MAX_CALLBACK];
    // SAFETY: The owner of the outstanding request supplies this function
    // and guarantees synchronous execution. No store operation retains it.
    let length = unsafe {
        invoke(
            input.as_ptr(),
            input.len() as u64,
            output.as_mut_ptr(),
            output.len() as u64,
        )
    };
    let len = length.unsigned_abs() as usize;
    ensure!(
        len > 0 && len <= output.len(),
        "invalid host callback result length"
    );
    if length < 0 {
        bail!(
            "host callback failed: {}",
            String::from_utf8_lossy(&output[..len])
        );
    }
    serde_json::from_slice(&output[..len]).map_err(|e| format_err!("invalid host result list: {e}"))
}

impl Host {
    fn handles(&self) -> &values::Handles {
        &self.store.data().handles
    }

    fn handles_mut(&mut self) -> &mut values::Handles {
        &mut self.store.data_mut().handles
    }

    fn new(request: &Json) -> Result<Self> {
        let fuel = number(request, "fuel", 10_000_000, 1_000_000_000)?;
        ensure!(fuel > 0, "fuel must be positive");
        let mut config = Config::new();
        config
            .consume_fuel(true)
            .max_wasm_stack(512 * 1024)
            .wasm_multi_memory(true)
            .wasm_component_model(true)
            .wasm_component_model_async(true)
            .concurrency_support(true)
            .wasm_component_model_error_context(true)
            .wasm_component_model_map(true)
            .wasm_component_model_fixed_length_lists(true)
            // Don't leave process-wide trap handlers installed in a dynamic
            // library that the application is allowed to close.
            .signals_based_traps(false)
            .memory_reservation(16 << 20)
            .memory_reservation_for_growth(2 << 20)
            .memory_guard_size(0);
        let engine = Engine::new(&config)?;
        let mut store = Store::new(&engine, Budget::new(request)?);
        store.limiter(|data| data);
        store.set_fuel(fuel)?;
        Ok(Self {
            store,
            engine,
            fuel,
            core: HashMap::new(),
            components: HashMap::new(),
            names: HashMap::new(),
            sync_exports: HashMap::new(),
            owners: Default::default(),
            code_left: 64 << 20,
        })
    }

    fn run(&mut self, query: &Json, bytes: &[u8]) -> Result<Reply> {
        ensure!(
            !self.store.data().stalled,
            "Wasm store was interrupted; close this host"
        );
        let result = self.dispatch(query, bytes);
        if !self.store.data().stalled {
            for value in std::mem::take(&mut self.store.data_mut().discard) {
                values::dispose(&mut self.store, value);
            }
            self.flush_drops()?;
        }
        result
    }

    fn dispatch(&mut self, query: &Json, bytes: &[u8]) -> Result<Reply> {
        self.store.set_fuel(self.fuel)?;
        self.store.data_mut().calls_left = 4096;
        let op = field(query, "op")?;
        if op == "poll" {
            return self.poll(query);
        }
        if op == "drop" {
            self.cancel(&query["handle"])?;
            return Ok(Reply::Json(Json::Null));
        }
        if op == "binary-bindings" {
            let world = query["world"].as_str().filter(|s| !s.is_empty());
            let (r, id) = bindings::decode(bytes, world)?;
            return Ok(Reply::Bytes(bindings::generate(&r, id)?.into_bytes()));
        }
        if matches!(op, "bindings" | "resolve" | "targets" | "wrap") {
            return wit::process(op, query, bytes);
        }
        if matches!(op, "compose" | "link") {
            return compose::process(op, query, bytes);
        }
        if op == "wit" {
            let package = bindings::package(bytes)?;
            let mut printer = wit_component::WitPrinter::default();
            printer
                .print(package.resolve(), package.package(), &[])
                .map_err(|e| format_err!("WIT: {e:#}"))?;
            let text: String = printer.output.into();
            return Ok(Reply::Json(Json::String(text)));
        }
        let name = field(query, "name")?;
        if op == "load" {
            ensure!(
                self.components.len() + self.core.len() < MAX_MODULES,
                "module limit reached"
            );
            ensure!(
                !self.core.contains_key(name) && !self.components.contains_key(name),
                "duplicate module name"
            );
            ensure!(
                bytes.len() <= self.code_left,
                "combined Wasm input exceeds budget"
            );
            let bindings = imports(query)?;
            let modules = match query.get("modules") {
                None => Vec::new(),
                Some(names) => serde_json::from_value::<Vec<String>>(names.clone())
                    .map_err(|_| format_err!("invalid list of module dependencies"))?,
            };
            ensure!(modules.len() <= MAX_MODULES, "too many dependencies");
            let kind = match bytes.get(..8) {
                Some(b"\0asm\x01\0\0\0") => {
                    self.load_core(name, bytes, &bindings, &modules)?;
                    "module"
                }
                Some(b"\0asm\x0d\0\x01\0") => {
                    self.load_component(name, bytes, &bindings, &modules)?;
                    "component"
                }
                _ => bail!("expected a core Wasm binary or component"),
            };
            self.code_left -= bytes.len();
            return Ok(Reply::Json(Json::String(kind.into())));
        }
        if op == "read" || op == "write" || op == "pages" || op == "grow" {
            return self.memory(name, op, query, bytes);
        }
        ensure!(
            matches!(op, "call" | "wave" | "start"),
            "unknown Wasm request"
        );
        let export = field(query, "export")?;
        let interface = query["interface"].as_str().unwrap_or_default();
        let args = query["arguments"]
            .as_array()
            .ok_or_else(|| format_err!("expected an argument list"))?;
        if let Some(instance) = self.core.get(name).copied() {
            ensure!(
                interface.is_empty() && op == "call",
                "a core function takes plain numeric arguments"
            );
            return self.call_core(instance, export, args);
        }
        let instance = self
            .components
            .get(name)
            .copied()
            .ok_or_else(|| format_err!("unknown module {name}"))?;
        ensure!(
            !self.owners.private(name, export),
            "missing component export {export}"
        );
        let export = match self.names.get(name) {
            Some(names) => names
                .internal(export)
                .ok_or_else(|| format_err!("missing component export {export}"))?,
            None => std::borrow::Cow::Borrowed(export),
        };
        self.call_component(instance, interface, &export, args, op)
    }
}

impl Provider {
    fn request(&self, request: &[u8], bytes: &[u8], handler: Option<Callback>) -> Result<Reply> {
        let query: Json = serde_json::from_slice(request)
            .map_err(|e| format_err!("invalid Wasm request: {e}"))?;
        let mut guard = self
            .0
            .try_lock()
            .map_err(|_| format_err!("Wasm host is busy or unavailable"))?;
        if field(&query, "op")? == "init" {
            ensure!(guard.is_none(), "Wasm host is already initialized");
            *guard = Some(Host::new(&query)?);
            return Ok(Reply::Json(Json::Null));
        }
        let host = guard
            .as_mut()
            .ok_or_else(|| format_err!("Wasm host is not initialized"))?;
        host.store.data_mut().callback = handler;
        let reply = host.run(&query, bytes);
        host.store.data_mut().callback = None;
        reply
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn teyra_wasm_abi() -> u32 {
    1
}

#[unsafe(no_mangle)]
pub extern "C" fn teyra_wasm_create() -> *mut Provider {
    Box::into_raw(Box::new(Provider(Mutex::new(None))))
}

/// # Safety
/// The pointer must be from create(), with no call in progress. Destroy once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn teyra_wasm_destroy(host: *mut Provider) {
    if !host.is_null() {
        // SAFETY: ownership is transferred by the matching Teyra resource.
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(host) })));
    }
}

/// # Safety
/// Both slices must remain valid for this call. The request and response
/// never borrow guest memory. The Teyra lease keeps host and callback alive.
/// status and size are distinct writable outputs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn teyra_wasm_request(
    host: *const Provider,
    request: *const u8,
    request_len: u64,
    data: *const u8,
    data_len: u64,
    callback: Option<Callback>,
    status: *mut i32,
    size: *mut u64,
) -> *mut u8 {
    if host.is_null() || status.is_null() || size.is_null() {
        return ptr::null_mut();
    }
    let result = catch_unwind(AssertUnwindSafe(|| -> Result<(i32, Vec<u8>)> {
        ensure!(
            !request.is_null() && request_len > 0 && request_len <= MAX_REQUEST as u64,
            "invalid request size"
        );
        ensure!(
            data_len <= MAX_TRANSFER as u64 && (data_len == 0 || !data.is_null()),
            "invalid binary size"
        );
        // SAFETY: verified lengths, buffers and owner are held for this call.
        let host = unsafe { &*host };
        let request = unsafe { slice::from_raw_parts(request, request_len as usize) };
        let bytes = if data_len == 0 {
            &[]
        } else {
            unsafe { slice::from_raw_parts(data, data_len as usize) }
        };
        match host.request(request, bytes, callback)? {
            Reply::Json(json) => {
                let bytes = serde_json::to_vec(&json).map_err(|e| format_err!("{e}"))?;
                ensure!(
                    bytes.len() <= MAX_REQUEST,
                    "Wasm result exceeds the transfer limit"
                );
                Ok((0, bytes))
            }
            Reply::Bytes(bytes) => Ok((1, bytes)),
        }
    }));
    let (code, bytes) = match result {
        Ok(Ok(reply)) => reply,
        Ok(Err(error)) => (
            -1,
            format!("{error:#}")
                .chars()
                .take(4096)
                .collect::<String>()
                .into_bytes(),
        ),
        Err(_) => (-1, b"Wasm provider failed; close this host".to_vec()),
    };
    // SAFETY: valid Teyra out parameters. The matching free takes back the box.
    unsafe {
        *status = code;
        *size = bytes.len() as u64;
    }
    Box::into_raw(bytes.into_boxed_slice()) as *mut u8
}

/// # Safety
/// Exactly the buffer and the length returned by request(), once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn teyra_wasm_free(bytes: *mut u8, size: u64) {
    if !bytes.is_null() {
        // SAFETY: these are the same parts as the boxed slice in request().
        unsafe {
            drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
                bytes,
                size as usize,
            )));
        }
    }
}
