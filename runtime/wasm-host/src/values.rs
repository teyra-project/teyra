//! Typed canonical values. JSON integers stay exact through 64 bits, including
//! above 2^53. Cases and options are tagged to distinguish nested nulls.
use crate::limits::{Budget, MAX_DEPTH, MAX_HANDLES, MAX_VALUES};
use crate::tasks::sync;
use serde_json::{Value as Json, json};
use std::{
    collections::{HashMap, HashSet},
    sync::atomic::{AtomicU64, Ordering},
};
use wasmtime::{
    Result, Store, bail,
    component::{Type, Val},
    ensure, format_err,
};

pub fn float(n: &Json) -> Result<f64> {
    Ok(match n.as_str() {
        Some("nan") => f64::NAN,
        Some("inf") => f64::INFINITY,
        Some("-inf") => f64::NEG_INFINITY,
        _ => n
            .as_f64()
            .ok_or_else(|| format_err!("expected a floating-point value"))?,
    })
}

pub fn real(n: f64) -> Json {
    if n.is_nan() {
        json!("nan")
    } else if n == f64::INFINITY {
        json!("inf")
    } else if n == f64::NEG_INFINITY {
        json!("-inf")
    } else {
        json!(n)
    }
}

fn text(v: &Json) -> Result<&str> {
    v.as_str().ok_or_else(|| format_err!("expected a string"))
}

fn array(v: &Json) -> Result<&[Json]> {
    let items = v.as_array().ok_or_else(|| format_err!("expected a list"))?;
    ensure!(items.len() <= MAX_VALUES, "component list exceeds budget");
    Ok(items)
}

fn tag(v: &Json) -> Result<(&str, &Json)> {
    let object = v
        .as_object()
        .ok_or_else(|| format_err!("expected a tagged value"))?;
    ensure!(object.len() == 1, "expected a single case");
    let (name, data) = object.iter().next().unwrap();
    Ok((name, data))
}

pub(super) fn next_handle() -> Result<u64> {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    NEXT.try_update(Ordering::Relaxed, Ordering::Relaxed, |v| v.checked_add(1))
        .map_err(|_| format_err!("component handles exhausted"))
}

pub(super) fn handle_id(v: &Json) -> Result<u64> {
    v["$handle"]
        .as_u64()
        .ok_or_else(|| format_err!("expected a live component handle"))
}

#[derive(Default)]
pub struct Handles {
    pub(super) in_call: HashSet<u64>,
    pub(super) tasks: HashMap<u64, crate::tasks::Task>,
    pub(super) live: HashMap<u64, (Val, Type)>,
    pub(super) readers: HashMap<u64, crate::channel::Reader>,
    pub(super) structured: crate::structured::Pool,
    pub(super) queued: std::sync::Arc<std::sync::atomic::AtomicUsize>,
}

// Consumption is deferred until every argument has passed type checking.
// An owned resource may not simultaneously be borrowed elsewhere in a call.
type CreateResource<'a> = dyn FnMut(wasmtime::component::ResourceType, u32) -> Result<Val> + 'a;
#[derive(Default)]
pub struct Transfers<'a> {
    create: Option<&'a mut CreateResource<'a>>,
    pub moved: HashSet<u64>,
    borrowed: HashSet<u64>,
    count: usize,
}

impl<'a> Transfers<'a> {
    pub fn creating(create: &'a mut CreateResource<'a>) -> Self {
        Self {
            create: Some(create),
            ..Default::default()
        }
    }
}

impl Handles {
    pub fn count(&self) -> usize {
        self.live.len() + self.readers.len() + self.structured.len() + self.tasks.len()
    }

    fn pinned(&self, id: u64) -> bool {
        self.in_call.contains(&id) || self.tasks.values().any(|t| t.borrowed.contains(&id))
    }

    pub fn drop_value(store: &mut Store<Budget>, handle: &Json) -> Result<()> {
        let id = handle_id(handle)?;
        let registry = &mut store.data_mut().handles;
        ensure!(
            !registry.pinned(id),
            "resource borrowed by a component task"
        );
        let (v, _) = registry
            .live
            .remove(&id)
            .ok_or_else(|| format_err!("invalid or expired handle"))?;
        match v {
            Val::Resource(r) if crate::resources::release_host(store, r)? => Ok(()),
            Val::Resource(r) => sync(store, async |store| r.resource_drop_async(store).await),
            Val::Future(mut f) => f.close(store),
            Val::Stream(mut s) => s.close(store),
            Val::ErrorContext(_) => Ok(()),
            _ => bail!("invalid handle type"),
        }
    }

    pub fn move_into_call(&mut self, transfers: Transfers) -> HashSet<u64> {
        for id in transfers.moved {
            self.live.remove(&id);
        }
        transfers.borrowed
    }

    fn parameter(&self, t: &Type, v: &Json, transfers: &mut Transfers) -> Result<Val> {
        if let Type::Own(ty) = t
            && let Some(new) = v.get("$new")
        {
            ensure!(
                v.as_object().is_some_and(|o| o.len() == 1),
                "ambiguous resource creation"
            );
            let rep = new
                .as_u64()
                .and_then(|v| u32::try_from(v).ok())
                .ok_or_else(|| format_err!("invalid host resource id"))?;
            let create = transfers.create.as_mut().ok_or_else(|| {
                format_err!("resources can only be created by their host callback")
            })?;
            return create(*ty, rep);
        }
        let id = handle_id(v)?;
        let (value, actual) = self
            .live
            .get(&id)
            .ok_or_else(|| format_err!("invalid or expired component handle"))?;
        let valid = match (t, value) {
            (Type::Own(expected), Val::Resource(r)) => r.owned() && *expected == r.ty(),
            (Type::Borrow(expected), Val::Resource(r)) => *expected == r.ty(),
            (Type::Future(_), Val::Future(_))
            | (Type::Stream(_), Val::Stream(_))
            | (Type::ErrorContext, Val::ErrorContext(_)) => actual == t,
            _ => false,
        };
        ensure!(valid, "handle belongs to a different resource type");
        ensure!(
            !transfers.moved.contains(&id),
            "handle already moved in this call"
        );
        if matches!(t, Type::Borrow(_)) {
            transfers.borrowed.insert(id);
        } else {
            ensure!(
                !transfers.borrowed.contains(&id) && !self.pinned(id),
                "cannot move a borrowed handle"
            );
            transfers.moved.insert(id);
        }
        Ok(value.clone())
    }

    pub fn lower(
        &self,
        t: &Type,
        v: &Json,
        transfers: &mut Transfers,
        depth: usize,
    ) -> Result<Val> {
        transfers.count += 1;
        ensure!(
            depth < MAX_DEPTH && transfers.count <= MAX_VALUES,
            "component argument exceeds budget"
        );
        let next = depth + 1;
        macro_rules! int {
            ($f:ident) => {
                v.$f()
                    .and_then(|x| x.try_into().ok())
                    .ok_or_else(|| format_err!("expected integer in {t:?} range"))?
            };
        }
        let payload = |ty: Option<Type>,
                       data: &Json,
                       transfers: &mut Transfers|
         -> Result<Option<Box<Val>>> {
            match ty {
                Some(inner) => Ok(Some(Box::new(self.lower(&inner, data, transfers, next)?))),
                None => {
                    ensure!(data.is_null(), "case takes no payload");
                    Ok(None)
                }
            }
        };
        Ok(match t {
            Type::Bool => Val::Bool(v.as_bool().ok_or_else(|| format_err!("expected bool"))?),
            Type::S8 => Val::S8(int!(as_i64)),
            Type::S16 => Val::S16(int!(as_i64)),
            Type::S32 => Val::S32(int!(as_i64)),
            Type::S64 => Val::S64(v.as_i64().ok_or_else(|| format_err!("expected s64"))?),
            Type::U8 => Val::U8(int!(as_u64)),
            Type::U16 => Val::U16(int!(as_u64)),
            Type::U32 => Val::U32(int!(as_u64)),
            Type::U64 => Val::U64(v.as_u64().ok_or_else(|| format_err!("expected u64"))?),
            Type::Float32 => Val::Float32(float(v)? as f32),
            Type::Float64 => Val::Float64(float(v)?),
            Type::Char => {
                let mut it = text(v)?.chars();
                let c = it.next().ok_or_else(|| format_err!("expected char"))?;
                ensure!(it.next().is_none(), "expected one Unicode scalar");
                Val::Char(c)
            }
            Type::String => Val::String(text(v)?.into()),
            Type::List(item) => {
                let ty = item.ty();
                Val::List(
                    array(v)?
                        .iter()
                        .map(|s| self.lower(&ty, s, transfers, next))
                        .collect::<Result<_>>()?,
                )
            }
            Type::FixedLengthList(item) => {
                let ty = item.ty();
                let items = array(v)?;
                ensure!(
                    items.len() == item.len() as usize,
                    "wrong fixed list length"
                );
                Val::FixedLengthList(
                    items
                        .iter()
                        .map(|s| self.lower(&ty, s, transfers, next))
                        .collect::<Result<_>>()?,
                )
            }
            Type::Map(m) => {
                let (k, t) = (m.key(), m.value());
                let mut entries = Vec::new();
                for item in array(v)? {
                    let kv = array(item)?;
                    ensure!(kv.len() == 2, "expected a map entry pair");
                    entries.push((
                        self.lower(&k, &kv[0], transfers, next)?,
                        self.lower(&t, &kv[1], transfers, next)?,
                    ));
                }
                Val::Map(entries)
            }
            Type::Record(record) => {
                let fields = v
                    .as_object()
                    .ok_or_else(|| format_err!("expected record"))?;
                ensure!(
                    fields.len() == record.fields().len(),
                    "record shape mismatch"
                );
                let mut entries = Vec::new();
                for field in record.fields() {
                    let value = fields
                        .get(field.name)
                        .ok_or_else(|| format_err!("missing field {}", field.name))?;
                    entries.push((
                        field.name.to_string(),
                        self.lower(&field.ty, value, transfers, next)?,
                    ));
                }
                Val::Record(entries)
            }
            Type::Tuple(tuple) => {
                let items = array(v)?;
                ensure!(items.len() == tuple.types().len(), "tuple arity mismatch");
                Val::Tuple(
                    tuple
                        .types()
                        .zip(items)
                        .map(|(t, item)| self.lower(&t, item, transfers, next))
                        .collect::<Result<_>>()?,
                )
            }
            Type::Variant(variant) => {
                let (label, data) = tag(v)?;
                let case = variant
                    .cases()
                    .find(|c| c.name == label)
                    .ok_or_else(|| format_err!("unknown variant case"))?;
                Val::Variant(label.to_string(), payload(case.ty, data, transfers)?)
            }
            Type::Enum(e) => {
                let s = text(v)?;
                ensure!(e.names().any(|n| n == s), "unknown enum case");
                Val::Enum(s.into())
            }
            Type::Option(opt) => Val::Option(if v.is_null() {
                None
            } else {
                let (name, data) = tag(v)?;
                ensure!(name == "some", "expected null or a some case");
                payload(Some(opt.ty()), data, transfers)?
            }),
            Type::Result(res) => {
                let (label, data) = tag(v)?;
                Val::Result(match label {
                    "ok" => Ok(payload(res.ok(), data, transfers)?),
                    "err" => Err(payload(res.err(), data, transfers)?),
                    _ => bail!("expected ok or err"),
                })
            }
            Type::Flags(f) => {
                let mut names = HashSet::new();
                let mut list = Vec::new();
                for item in array(v)? {
                    let s = text(item)?;
                    ensure!(
                        names.insert(s) && f.names().any(|n| n == s),
                        "duplicate or unknown flag"
                    );
                    list.push(s.to_string());
                }
                Val::Flags(list)
            }
            Type::Own(_)
            | Type::Borrow(_)
            | Type::Future(_)
            | Type::Stream(_)
            | Type::ErrorContext => self.parameter(t, v, transfers)?,
        })
    }

    pub fn lift(
        &mut self,
        v: &Val,
        count: &mut usize,
        depth: usize,
        ty: Option<Type>,
    ) -> Result<Json> {
        *count += 1;
        ensure!(
            depth < MAX_DEPTH && *count <= MAX_VALUES,
            "component result exceeds budget"
        );
        let next = depth + 1;
        let payload = |s: &mut Handles,
                       value: &Option<Box<Val>>,
                       n: &mut usize,
                       ty: Option<Type>|
         -> Result<Json> {
            match value {
                Some(v) => s.lift(v, n, next, ty),
                None => Ok(Json::Null),
            }
        };
        Ok(match v {
            Val::Bool(b) => json!(b),
            Val::S8(n) => json!(n),
            Val::S16(n) => json!(n),
            Val::S32(n) => json!(n),
            Val::S64(n) => json!(n),
            Val::U8(n) => json!(n),
            Val::U16(n) => json!(n),
            Val::U32(n) => json!(n),
            Val::U64(n) => json!(n),
            Val::Float32(n) => real(*n as f64),
            Val::Float64(n) => real(*n),
            Val::Char(c) => json!(c),
            Val::String(s) | Val::Enum(s) => json!(s),
            Val::List(values) | Val::FixedLengthList(values) => {
                let inner = match ty {
                    Some(Type::List(t)) => Some(t.ty()),
                    Some(Type::FixedLengthList(t)) => Some(t.ty()),
                    _ => None,
                };
                Json::Array(
                    values
                        .iter()
                        .map(|v| self.lift(v, count, next, inner.clone()))
                        .collect::<Result<_>>()?,
                )
            }
            Val::Tuple(values) => {
                let mut types = match &ty {
                    Some(Type::Tuple(t)) => Some(t.types()),
                    _ => None,
                };
                Json::Array(
                    values
                        .iter()
                        .map(|v| self.lift(v, count, next, types.as_mut().and_then(|it| it.next())))
                        .collect::<Result<_>>()?,
                )
            }
            Val::Map(entries) => {
                let (key, item) = match ty {
                    Some(Type::Map(t)) => (Some(t.key()), Some(t.value())),
                    _ => (None, None),
                };
                Json::Array(
                    entries
                        .iter()
                        .map(|(k, v)| {
                            Ok(Json::Array(vec![
                                self.lift(k, count, next, key.clone())?,
                                self.lift(v, count, next, item.clone())?,
                            ]))
                        })
                        .collect::<Result<_>>()?,
                )
            }
            Val::Record(fields) => {
                let mut types = match &ty {
                    Some(Type::Record(t)) => Some(t.fields()),
                    _ => None,
                };
                Json::Object(
                    fields
                        .iter()
                        .map(|(name, v)| {
                            let child = types.as_mut().and_then(|it| it.next()).map(|f| f.ty);
                            Ok((name.clone(), self.lift(v, count, next, child)?))
                        })
                        .collect::<Result<_>>()?,
                )
            }
            Val::Variant(name, value) => {
                let child = match ty {
                    Some(Type::Variant(t)) => t.cases().find(|c| c.name == name).and_then(|c| c.ty),
                    _ => None,
                };
                json!({(name): payload(self,value,count,child)?})
            }
            Val::Option(Some(v)) => {
                let child = match ty {
                    Some(Type::Option(t)) => Some(t.ty()),
                    _ => None,
                };
                json!({"some":self.lift(v,count,next,child)?})
            }
            Val::Option(None) => Json::Null,
            Val::Result(Ok(v)) => {
                let child = match ty {
                    Some(Type::Result(t)) => t.ok(),
                    _ => None,
                };
                json!({"ok":payload(self,v,count,child)?})
            }
            Val::Result(Err(v)) => {
                let child = match ty {
                    Some(Type::Result(t)) => t.err(),
                    _ => None,
                };
                json!({"err":payload(self,v,count,child)?})
            }
            Val::Flags(flags) => json!(flags),
            value => {
                let ty = ty.ok_or_else(|| format_err!("missing canonical type for handle"))?;
                ensure!(
                    self.live.len() < MAX_HANDLES,
                    "too many live component handles"
                );
                let kind = match value {
                    Val::Resource(_) => "resource",
                    Val::Future(_) => "future",
                    Val::Stream(_) => "stream",
                    Val::ErrorContext(_) => "error-context",
                    _ => bail!("unknown component value"),
                };
                let id = next_handle()?;
                self.live.insert(id, (value.clone(), ty));
                json!({"$handle": id, "kind": kind})
            }
        })
    }
}

// WAVE has no store to own returned resources. Detect nested handles before
// starting the guest, including cases that may not actually be selected.
pub fn needs_store(ty: &Type) -> bool {
    match ty {
        Type::Own(_) | Type::Borrow(_) | Type::Future(_) | Type::Stream(_) | Type::ErrorContext => {
            true
        }
        Type::Option(t) => needs_store(&t.ty()),
        Type::List(t) => needs_store(&t.ty()),
        Type::FixedLengthList(t) => needs_store(&t.ty()),
        Type::Record(t) => t.fields().any(|f| needs_store(&f.ty)),
        Type::Tuple(t) => t.types().any(|v| needs_store(&v)),
        Type::Variant(t) => t.cases().any(|c| c.ty.as_ref().is_some_and(needs_store)),
        Type::Result(t) => {
            t.ok().as_ref().is_some_and(needs_store) || t.err().as_ref().is_some_and(needs_store)
        }
        Type::Map(t) => needs_store(&t.key()) || needs_store(&t.value()),
        _ => false,
    }
}

// A failed result conversion must not leak handles that the owner never
// received. Drop from the original value tree, even past the failing field.
pub fn dispose(store: &mut Store<Budget>, value: Val) {
    match value {
        Val::Resource(r) => {
            if crate::resources::release_host(store, r).unwrap_or(true) {
                return;
            }
            let _ = sync(store, async |store| r.resource_drop_async(store).await);
        }
        Val::Future(mut f) => {
            let _ = f.close(store);
        }
        Val::Stream(mut s) => {
            let _ = s.close(store);
        }
        Val::List(items) | Val::Tuple(items) | Val::FixedLengthList(items) => {
            for item in items {
                dispose(store, item);
            }
        }
        Val::Map(items) => {
            for (key, val) in items {
                dispose(store, key);
                dispose(store, val);
            }
        }
        Val::Record(items) => {
            for (_, item) in items {
                dispose(store, item);
            }
        }
        Val::Option(Some(v))
        | Val::Variant(_, Some(v))
        | Val::Result(Ok(Some(v)))
        | Val::Result(Err(Some(v))) => dispose(store, *v),
        _ => (),
    }
}
