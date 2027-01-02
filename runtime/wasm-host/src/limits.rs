use crate::Callback;
use serde_json::Value;
use wasmtime::{ResourceLimiter, Result, ensure, format_err};

pub const MAX_TRANSFER: usize = 16 * 1024 * 1024;
pub const MAX_REQUEST: usize = 4 * 1024 * 1024;
pub const MAX_CALLBACK: usize = 256 * 1024;
pub const MAX_VALUES: usize = 65_536;
pub const MAX_HANDLES: usize = 4096;
pub const MAX_DEPTH: usize = 64;
pub const MAX_MODULES: usize = 32;

pub struct Budget {
    memory: usize,
    tables: usize,
    memory_requested: usize,
    table_requested: usize,
    pub callback: Option<Callback>,
    pub resources: crate::resources::Resources,
    pub drops: std::collections::VecDeque<(wasmtime::component::Func, u32)>,
    pub discard: Vec<wasmtime::component::Val>,
    pub handles: crate::values::Handles,
    pub calls_left: usize,
    pub stalled: bool,
}

pub fn number(query: &Value, key: &str, default: u64, max: u64) -> Result<u64> {
    let n = match query.get(key) {
        Some(v) => v.as_u64().ok_or_else(|| format_err!("invalid {key}"))?,
        None => default,
    };
    ensure!(n <= max, "{key} exceeds the host limit");
    Ok(n)
}

impl Budget {
    pub fn new(request: &Value) -> Result<Self> {
        let bytes = number(request, "memoryBytes", 64 << 20, 512 << 20)?;
        ensure!(bytes >= 65_536, "memoryBytes must allow at least one page");
        Ok(Self {
            memory: bytes as usize,
            tables: 262_144,
            memory_requested: 0,
            table_requested: 0,
            callback: None,
            resources: Default::default(),
            drops: Default::default(),
            discard: Vec::new(),
            handles: Default::default(),
            calls_left: 0,
            stalled: false,
        })
    }
}

// Limits are cumulative across the whole store, including private memories and
// all packages involved in a composition. A failed grow must not consume quota.
impl ResourceLimiter for Budget {
    fn memory_growing(
        &mut self,
        current: usize,
        desired: usize,
        max: Option<usize>,
    ) -> Result<bool> {
        let bytes = desired.saturating_sub(current);
        if bytes > self.memory || max.is_some_and(|n| desired > n) {
            return Ok(false);
        }
        self.memory -= bytes;
        self.memory_requested = bytes;
        Ok(true)
    }

    fn memory_grow_failed(&mut self, _: wasmtime::Error) -> Result<()> {
        self.memory += std::mem::take(&mut self.memory_requested);
        Ok(())
    }

    fn table_growing(
        &mut self,
        current: usize,
        desired: usize,
        max: Option<usize>,
    ) -> Result<bool> {
        let elements = desired.saturating_sub(current);
        if elements > self.tables || max.is_some_and(|n| desired > n) {
            return Ok(false);
        }
        self.tables -= elements;
        self.table_requested = elements;
        Ok(true)
    }

    fn table_grow_failed(&mut self, _: wasmtime::Error) -> Result<()> {
        self.tables += std::mem::take(&mut self.table_requested);
        Ok(())
    }

    fn instances(&self) -> usize {
        256
    }
    fn memories(&self) -> usize {
        128
    }
    fn tables(&self) -> usize {
        256
    }
}
