//! Bridge arbitrary component payloads to the dynamic Val API. Static readers
//! remain the fast path. A small, store-local component owns the read end,
//! keeping the canonical ABI and asynchronous copies inside Wasmtime.
use crate::tasks::sync;
use crate::{
    Host, Reply,
    limits::{Budget, MAX_DEPTH},
    values::dispose,
};
use serde_json::json;
use wasmtime::{
    Engine, Result, Store, bail,
    component::{Component, Func, Linker, ResourceType, Type, Val},
    ensure, format_err,
};

const CAPACITY: usize = 16;

#[derive(Default)]
struct Schema {
    declarations: String,
    resources: Vec<ResourceType>,
    nodes: usize,
    text_bytes: usize,
}

// Quote component names as escaped UTF-8 bytes. No document, path, raw
// identifier or executable source from a guest is included in this template.
impl Schema {
    fn word(&mut self, name: &str) -> Result<String> {
        self.text_bytes = self.text_bytes.saturating_add(name.len());
        ensure!(self.text_bytes <= 32768, "oversized async type names");
        Ok(name.bytes().map(|x| format!("\\{x:02x}")).collect())
    }
    fn named(&mut self, body: String) -> String {
        let n = self.declarations.len();
        self.declarations.push_str(&format!(
            "(type $def{n} ({body})) (export $t{n} \"shape{n}\" (type $def{n}))\n"
        ));
        format!("$t{n}")
    }

    // Return the WAT type and an upper bound for the inline data in 8-byte
    // words. Variable-size tails use a separate bounded bump allocator.
    fn field(&mut self, ty: &Type, depth: usize) -> Result<(String, usize)> {
        use Type::*;
        self.nodes += 1;
        ensure!(
            self.nodes <= 2048 && depth <= MAX_DEPTH,
            "async type exceeds the schema budget"
        );
        let next = depth + 1;
        let scalar = match ty {
            Bool => "bool",
            Char => "char",
            String => "string",
            S8 => "s8",
            S16 => "s16",
            S32 => "s32",
            S64 => "s64",
            U8 => "u8",
            U16 => "u16",
            U32 => "u32",
            U64 => "u64",
            Float32 => "f32",
            Float64 => "f64",
            ErrorContext => "error-context",
            _ => "",
        };
        if !scalar.is_empty() {
            return Ok((scalar.to_owned(), 1));
        }
        let mut words = 1usize;
        let expr = match ty {
            Record(record) => {
                let mut s = "record".to_owned();
                words = 0;
                for f in record.fields() {
                    let (t, w) = self.field(&f.ty, next)?;
                    words = words.saturating_add(w);
                    s.push_str(&format!(" (field \"{}\" {t})", self.word(f.name)?));
                }
                self.named(s)
            }
            Tuple(tuple) => {
                let mut s = "(tuple".to_owned();
                words = 0;
                for ty in tuple.types() {
                    let (t, w) = self.field(&ty, next)?;
                    words = words.saturating_add(w);
                    s.push_str(&format!(" {t}"));
                }
                format!("{s})")
            }
            Variant(v) => {
                let mut s = "variant".to_owned();
                for c in v.cases() {
                    let (t, w) = if let Some(ty) = c.ty {
                        self.field(&ty, next)?
                    } else {
                        (Default::default(), 0)
                    };
                    words = words.max(1 + w);
                    s.push_str(&format!(" (case \"{}\" {t})", self.word(c.name)?));
                }
                self.named(s)
            }
            Enum(e) => {
                let mut s = "enum".to_owned();
                for name in e.names() {
                    s.push_str(&format!(" \"{}\"", self.word(name)?));
                }
                self.named(s)
            }
            Flags(fs) => {
                let mut s = "flags".to_owned();
                words = fs.names().len().div_ceil(64);
                for name in fs.names() {
                    s.push_str(&format!(" \"{}\"", self.word(name)?));
                }
                self.named(s)
            }
            Option(o) => {
                let (t, w) = self.field(&o.ty(), next)?;
                words = 1 + w;
                format!("(option {t})")
            }
            Result(r) => {
                let (ok, a) = if let Some(t) = r.ok() {
                    self.field(&t, next)?
                } else {
                    (Default::default(), 0)
                };
                let (err, b) = if let Some(t) = r.err() {
                    let (t, n) = self.field(&t, next)?;
                    (format!("(error {t})"), n)
                } else {
                    (Default::default(), 0)
                };
                words = 1 + a.max(b);
                format!("(result {ok} {err})")
            }
            List(l) => format!("(list {})", self.field(&l.ty(), next)?.0),
            FixedLengthList(l) => {
                let (t, w) = self.field(&l.ty(), next)?;
                words = w.saturating_mul(l.len() as usize);
                format!("(list {t} {})", l.len())
            }
            Map(m) => format!(
                "(map {} {})",
                self.field(&m.key(), next)?.0,
                self.field(&m.value(), next)?.0
            ),
            Future(f) => format!("(future {})", self.payload(f.ty(), next)?),
            Stream(s) => format!("(stream {})", self.payload(s.ty(), next)?),
            Own(resource) => {
                let index = match self.resources.iter().position(|r| r == resource) {
                    Some(n) => n,
                    None => {
                        let n = self.resources.len();
                        self.resources.push(*resource);
                        n
                    }
                };
                format!("(own $resource{index})")
            }
            Borrow(_) => bail!("a borrowed resource cannot outlive an async call"),
            _ => unreachable!(),
        };
        ensure!(
            words <= (65536 - 16) / 8,
            "async item inline layout exceeds one page"
        );
        Ok((expr, words))
    }
    fn payload(&mut self, ty: Option<Type>, depth: usize) -> Result<String> {
        match ty {
            Some(t) => Ok(self.field(&t, depth)?.0),
            None => Ok(String::new()),
        }
    }

    fn source(&mut self, ty: &Type, stream: bool) -> Result<String> {
        let item = self.field(ty, 0)?.0;
        let mut defs = String::new();
        for n in 0..self.resources.len() {
            defs.push_str(&format!(
                "(import \"r{n}\" (type $resource{n} (sub resource)))\n"
            ));
        }
        defs.push_str(&self.declarations);
        let text = include_str!("read-channel.wat.in")
            .replace("@KIND@", if stream { "stream" } else { "future" })
            .replace("@COUNT-TYPE@", if stream { "i32" } else { "" })
            .replace("@COUNT@", if stream { "i32.const 1" } else { "" })
            .replace("@DEFS@", &defs)
            .replace("@ITEM@", &item);
        ensure!(
            text.len() <= 512 * 1024,
            "async type exceeds the adapter size limit"
        );
        Ok(text)
    }
}

struct Adapter {
    stream: bool,
    payload: Type,
    start: Func,
    advance: Func,
    item: Func,
    cancel: Func,
    stop: Func,
}

fn run(store: &mut Store<Budget>, f: Func, args: &[Val], results: &mut [Val]) -> Result<()> {
    sync(store, async |store| {
        f.call_async(store, args, results).await
    })
}

impl Adapter {
    fn new(
        engine: &Engine,
        store: &mut Store<Budget>,
        payload: Type,
        stream: bool,
        owners: &crate::live::owners::Owners,
    ) -> Result<Self> {
        let mut schema = Schema::default();
        let text = schema.source(&payload, stream)?;
        let bytes = wat::parse_str(&text).map_err(|e| format_err!("invalid async adapter: {e}"))?;
        let component = Component::from_binary(engine, &bytes)?;
        let mut linker = Linker::new(engine);
        for (i, r) in schema.resources.into_iter().enumerate() {
            // Preserve the issuing instance's destructor even when the
            // reader is cancelled before the application observes the item.
            owners.bind(&mut linker.root(), store.data(), &format!("r{i}"), r)?;
        }
        let instance = sync(store, async |store| {
            linker.instantiate_async(store, &component).await
        })?;
        let mut get = |name: &str| {
            instance
                .get_func(&mut *store, name)
                .ok_or_else(|| format_err!("missing adapter function {name}"))
        };
        Ok(Self {
            stream,
            payload,
            start: get("start")?,
            advance: get("advance")?,
            item: get("item")?,
            cancel: get("cancel")?,
            stop: get("stop")?,
        })
    }

    fn step(&self, store: &mut Store<Budget>, cancel: bool) -> Result<(Option<Val>, bool)> {
        let mut result = [Val::Bool(false)];
        run(
            store,
            if cancel { self.cancel } else { self.advance },
            &[],
            &mut result,
        )?;
        let Val::U32(code) = result[0] else {
            bail!("invalid channel status")
        };
        if code == u32::MAX {
            return Ok((None, cancel));
        }
        // The canonical ABI packs the number of transferred items above
        // the low four status bits. Futures report only the status.
        let state = code & 15;
        ensure!(
            state <= 2 && code >> 4 <= 1,
            "unexpected channel read result"
        );
        let end = cancel || !self.stream || state != 0;
        let value = if self.stream {
            code >> 4 == 1
        } else {
            state == 0
        };
        if !value {
            return Ok((None, end));
        }
        run(store, self.item, &[], &mut result)?;
        let [Val::Tuple(mut fields)] = result else {
            bail!("invalid canonical payload")
        };
        ensure!(fields.len() == 3, "missing canonical payload");
        Ok((fields.pop(), end))
    }
}

// Wasmtime retains instantiated modules until Store teardown. Slots can be
// reused by the same payload shape and never grow beyond a fixed store quota.
#[derive(Default)]
pub(super) struct Pool {
    created: usize,
    idle: Vec<Adapter>,
    active: std::collections::HashMap<u64, Adapter>,
}
impl Pool {
    pub(super) fn active(&self, id: u64) -> bool {
        self.active.contains_key(&id)
    }
    pub(super) fn len(&self) -> usize {
        self.active.len()
    }
    fn obtain(
        &mut self,
        engine: &Engine,
        store: &mut Store<Budget>,
        ty: &Type,
        owners: &crate::live::owners::Owners,
    ) -> Result<Adapter> {
        let (stream, payload) = match ty {
            Type::Stream(t) => (true, t.ty()),
            Type::Future(t) => (false, t.ty()),
            _ => bail!("expected a future or stream"),
        };
        let payload = payload.ok_or_else(|| format_err!("expected a structured payload"))?;
        if let Some(i) = self
            .idle
            .iter()
            .position(|a| a.stream == stream && a.payload == payload)
        {
            return Ok(self.idle.swap_remove(i));
        }
        ensure!(
            self.created < CAPACITY,
            "structured channel adapter capacity reached"
        );
        // Even a failed instantiation may allocate resident VM state.
        self.created += 1;
        Adapter::new(engine, store, payload, stream, owners)
    }
}

impl Host {
    pub(super) fn open_structured(&mut self, id: u64) -> Result<()> {
        let ty = self
            .handles()
            .live
            .get(&id)
            .ok_or_else(|| format_err!("unknown channel"))?
            .1
            .clone();
        let mut pool = std::mem::take(&mut self.handles_mut().structured);
        let adapter = pool.obtain(&self.engine, &mut self.store, &ty, &self.owners);
        self.handles_mut().structured = pool;
        let adapter = adapter?;
        let (value, _) = self.handles_mut().live.remove(&id).unwrap();
        run(&mut self.store, adapter.start, &[value], &mut [])?;
        self.handles_mut().structured.active.insert(id, adapter);
        Ok(())
    }

    pub(super) fn read_structured(&mut self, id: u64, cancel: bool) -> Result<Reply> {
        let adapter = self
            .handles_mut()
            .structured
            .active
            .remove(&id)
            .ok_or_else(|| format_err!("expired channel"))?;
        let (value, done) = adapter.step(&mut self.store, cancel)?;
        let payload = adapter.payload.clone();
        if done {
            if let Err(err) = run(&mut self.store, adapter.stop, &[], &mut []) {
                if let Some(val) = value {
                    dispose(&mut self.store, val);
                }
                return Err(err);
            }
            self.handles_mut().structured.idle.push(adapter);
        } else {
            self.handles_mut().structured.active.insert(id, adapter);
        }
        let values = match value {
            Some(v) if !cancel => self.lift_results(vec![v], std::iter::once(payload), false)?,
            Some(v) => {
                dispose(&mut self.store, v);
                json!([])
            }
            None => json!([]),
        };
        Ok(Reply::Json(json!({"done":done,"values":values})))
    }
}
