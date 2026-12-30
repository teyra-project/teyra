//! Ownership of a resource lifted by the generic channel reader must end up
//! back in the component that defined its destructor. A canonical round trip
//! through that instance does this without observing its raw representation.
use crate::limits::Budget;
use crate::tasks::sync;
use wasm_encoder::{
    Alias, CanonicalFunctionSection, ComponentAliasSection, ComponentExportKind as Kind,
    ComponentExportSection, ComponentSection, ComponentTypeSection, ComponentValType, ExportKind,
    InstanceSection, RawSection,
};
use wasmparser::{
    ComponentDefinedType as Def, ComponentType, Parser, Payload, Validator, WasmFeatures,
    component_types::{ComponentAnyTypeId, ComponentEntityType as Item},
};
use wasmtime::{
    Result, Store,
    component::{Func, Instance, ResourceType, Type, Val},
    ensure, format_err,
};

#[derive(Default)]
pub(super) struct Relays(Vec<(ResourceType, Func)>);

pub(super) struct Extension {
    pub bytes: Vec<u8>,
    pub private: Vec<String>,
}

pub(super) fn extend(bytes: &[u8]) -> Result<Option<Extension>> {
    // Only components using own<T> and async channels need an extension.
    // A plain core module is never passed here. Keep the module bytes intact.
    let mut depth = 0;
    let mut channel = false;
    let mut own = false;
    let mut exports = Vec::new();
    for payload in Parser::new(0).parse_all(bytes) {
        match payload? {
            Payload::ModuleSection { .. } | Payload::ComponentSection { .. } => depth += 1,
            Payload::End(_) if depth != 0 => depth -= 1,
            Payload::ComponentExportSection(section) if depth == 0 => {
                for e in section {
                    exports.push(e?);
                }
            }
            Payload::ComponentTypeSection(section) if !channel || !own => {
                for ty in section {
                    match ty? {
                        ComponentType::Defined(Def::Future(_) | Def::Stream(_)) => channel = true,
                        ComponentType::Defined(Def::Own(_)) => own = true,
                        _ => {}
                    }
                }
            }
            _ => {}
        }
    }
    if !own || !channel {
        return Ok(None);
    }
    // Resolve index spaces from a validated original. No index or name
    // supplied by a guest is interpolated into code.
    let features = WasmFeatures::default()
        | WasmFeatures::CM_ERROR_CONTEXT
        | WasmFeatures::CM_FIXED_LENGTH_LISTS;
    let types = Validator::new_with_features(features).validate_all(bytes)?;
    let t = types.as_ref();
    let mut aliases = ComponentAliasSection::new();
    let mut resources = Vec::new();
    let mut next = t.component_type_count();
    let resource = |item: Item| {
        matches!(
            item,
            Item::Type {
                created: ComponentAnyTypeId::Resource(_),
                ..
            }
        )
    };
    for e in &exports {
        let Some(item) = t.component_item_for_export(e.name.name) else {
            continue;
        };
        if resource(item.ty) {
            resources.push(e.index);
        } else if let Item::Instance(id) = item.ty {
            for (name, field) in &t[id].exports {
                if resource(field.ty) {
                    aliases.alias(Alias::InstanceExport {
                        instance: e.index,
                        kind: Kind::Type,
                        name,
                    });
                    resources.push(next);
                    next += 1;
                }
            }
        }
        ensure!(
            resources.len() <= 128,
            "too many exported channel resource types"
        );
    }
    if resources.is_empty() {
        return Ok(None);
    }
    let mut prefix = String::from("teyra-owner");
    while exports.iter().any(|e| e.name.name.starts_with(&prefix)) {
        ensure!(prefix.len() < 128, "ambiguous channel owner namespace");
        prefix.push('x');
    }
    let mut bytes = bytes.to_vec();
    let core =
        wat::parse_str(r#"(module (func (export "move") (param i32) (result i32) local.get 0))"#)?;
    RawSection { id: 1, data: &core }.append_to_component(&mut bytes);
    InstanceSection::new()
        .instantiate(t.module_count(), std::iter::empty::<(&str, _)>())
        .append_to_component(&mut bytes);
    aliases
        .alias(Alias::CoreInstanceExport {
            instance: t.core_instance_count(),
            kind: ExportKind::Func,
            name: "move",
        })
        .append_to_component(&mut bytes);
    let mut private = Vec::new();
    let mut funcs = t.component_function_count();
    for (i, resource) in resources.into_iter().enumerate() {
        let public = format!("{prefix}{i}-type");
        let relay = format!("{prefix}{i}");
        ComponentExportSection::new()
            .export(&public, Kind::Type, resource, None)
            .append_to_component(&mut bytes);
        let mut defs = ComponentTypeSection::new();
        defs.defined_type().own(next);
        let own = ComponentValType::Type(next + 1);
        defs.function().params([("v", own)]).result(Some(own));
        defs.append_to_component(&mut bytes);
        CanonicalFunctionSection::new()
            .lift(t.function_count(), next + 2, [])
            .append_to_component(&mut bytes);
        ComponentExportSection::new()
            .export(&relay, Kind::Func, funcs, None)
            .append_to_component(&mut bytes);
        // Each component export also introduces an alias in its index space.
        next += 3;
        funcs += 2;
        private.push(relay);
    }
    Ok(Some(Extension { bytes, private }))
}
impl Relays {
    pub fn register(
        &mut self,
        store: &mut Store<Budget>,
        instance: Instance,
        names: &[String],
    ) -> Result<()> {
        for name in names {
            let f = instance
                .get_func(&mut *store, name)
                .ok_or_else(|| format_err!("missing resource relay"))?;
            let Some((_, Type::Own(ty))) = f.ty(&*store).params().next() else {
                return Err(format_err!("invalid resource relay"));
            };
            self.0.push((ty, f));
        }
        Ok(())
    }

    pub fn get(&self, ty: &ResourceType) -> Result<Func> {
        self.0
            .iter()
            .find_map(|(r, f)| (ty == r).then_some(*f))
            .ok_or_else(|| format_err!("channel resource has no accessible owner"))
    }

    pub fn restore(&self, store: &mut Store<Budget>, value: &mut Val) -> Result<()> {
        match value {
            Val::Resource(r) => {
                ensure!(r.owned(), "borrowed async payload");
                let f = self.get(&r.ty())?;
                let mut output = [Val::Bool(false)];
                sync(store, async |store| {
                    f.call_async(store, &[Val::Resource(*r)], &mut output).await
                })?;
                let [moved] = output;
                *value = moved;
            }
            Val::List(items) | Val::FixedLengthList(items) | Val::Tuple(items) => {
                for v in items {
                    self.restore(store, v)?;
                }
            }
            Val::Record(fields) => {
                for (_, v) in fields {
                    self.restore(store, v)?;
                }
            }
            Val::Map(entries) => {
                for (k, v) in entries {
                    self.restore(store, k)?;
                    self.restore(store, v)?;
                }
            }
            Val::Variant(_, Some(v))
            | Val::Option(Some(v))
            | Val::Result(Ok(Some(v)))
            | Val::Result(Err(Some(v))) => self.restore(store, v)?,
            _ => {}
        }
        Ok(())
    }
}
