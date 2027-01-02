//! A live client's canonical resource.drop receives a representation, not
//! a ResourceAny. Keep the defining instance's own destructor available as a
//! private lift, including definitions inside statically composed components.
//! No pointer, raw guest representation or new function is exposed to callers.
use crate::{
    Host,
    limits::{Budget, MAX_HANDLES},
    tasks::sync,
};
use std::collections::HashMap;
use wasm_encoder::{
    Alias, CanonicalFunctionSection, ComponentAliasSection, ComponentExportKind as Kind,
    ComponentExportSection, ComponentSection, ComponentTypeSection, PrimitiveValType, RawSection,
};
use wasmparser::{ComponentInstance, ComponentType, Parser, Payload, Validator, WasmFeatures};
use wasmtime::{
    Result, Store,
    component::{Func, Instance, LinkerInstance, ResourceType, Val},
    ensure, format_err,
};

#[derive(Default)]
pub(crate) struct Owners {
    types: Vec<(ResourceType, Option<Func>)>,
    prefixes: HashMap<String, String>,
}

pub(crate) struct Symbols {
    pub bytes: Vec<u8>,
    prefix: String,
    destructors: Vec<bool>,
}

enum Source {
    Local(u32, Option<u32>),
    Nested(u32, usize, bool),
}

#[derive(Default)]
struct Frame {
    code: Vec<u8>,
    children: HashMap<u32, Vec<bool>>,
    definitions: Vec<Source>,
    index: u32,
}

fn type_name(prefix: &str, i: usize) -> String {
    format!("{prefix}-type{i}")
}
fn drop_name(prefix: &str, i: usize) -> String {
    format!("{prefix}-drop{i}")
}

impl Frame {
    fn finish(&mut self, prefix: &str, mut types: u32, mut funcs: u32) -> Vec<bool> {
        let signature = types;
        if self
            .definitions
            .iter()
            .any(|s| matches!(s, Source::Local(_, Some(_))))
        {
            let mut ty = ComponentTypeSection::new();
            ty.function()
                .params([("id", PrimitiveValType::U32)])
                .result(None);
            ty.append_to_component(&mut self.code);
            types += 1;
        }
        let mut drops = Vec::new();
        for (index, src) in self.definitions.iter().enumerate() {
            let (resource, dtor) = match *src {
                Source::Local(ty, dtor) => {
                    if let Some(core) = dtor {
                        CanonicalFunctionSection::new()
                            .lift(core, signature, [])
                            .append_to_component(&mut self.code);
                    }
                    (ty, dtor.is_some())
                }
                Source::Nested(instance, i, has_drop) => {
                    let mut aliases = ComponentAliasSection::new();
                    let ty = type_name(prefix, i);
                    aliases.alias(Alias::InstanceExport {
                        instance,
                        kind: Kind::Type,
                        name: &ty,
                    });
                    if has_drop {
                        let dtor = drop_name(prefix, i);
                        aliases.alias(Alias::InstanceExport {
                            instance,
                            kind: Kind::Func,
                            name: &dtor,
                        });
                    }
                    aliases.append_to_component(&mut self.code);
                    types += 1;
                    (types - 1, has_drop)
                }
            };
            let mut exports = ComponentExportSection::new();
            exports.export(&type_name(prefix, index), Kind::Type, resource, None);
            types += 1;
            if dtor {
                // The lift/alias and its export each consume one function index.
                exports.export(&drop_name(prefix, index), Kind::Func, funcs, None);
                funcs += 2;
            }
            exports.append_to_component(&mut self.code);
            drops.push(dtor);
        }
        drops
    }
}

pub(crate) fn extend(bytes: &[u8]) -> Result<Option<Symbols>> {
    let mut found = false;
    for payload in Parser::new(0).parse_all(bytes) {
        if let Payload::ComponentTypeSection(s) = payload? {
            for t in s {
                if matches!(t?, ComponentType::Resource { .. }) {
                    found = true;
                    break;
                }
            }
            if found {
                break;
            }
        }
    }
    if !found {
        return Ok(None);
    }
    let mut prefix = "teyra-private".to_owned();
    while bytes.windows(prefix.len()).any(|b| b == prefix.as_bytes()) {
        ensure!(prefix.len() < 64, "ambiguous private resource namespace");
        prefix.push('x');
    }
    let features = WasmFeatures::default()
        | WasmFeatures::CM_ERROR_CONTEXT
        | WasmFeatures::CM_FIXED_LENGTH_LISTS;
    Validator::new_with_features(features).validate_all(bytes)?;
    // Use the validator's index spaces. This avoids assuming that declarations
    // precede aliases or that every type and function comes from one section.
    let mut validator = Validator::new_with_features(features);
    let mut frames = vec![Frame::default()];
    let mut module = false;
    for p in Parser::new(0).parse_all(bytes) {
        let p = p?;
        if module {
            module = !matches!(p, Payload::End(_));
        } else {
            let frame = frames
                .last_mut()
                .ok_or_else(|| format_err!("unbalanced component"))?;
            let scope = || {
                validator
                    .types(0)
                    .ok_or_else(|| format_err!("missing component scope"))
            };
            match &p {
                Payload::Version { .. } => frame.code.extend_from_slice(&bytes[..8]),
                Payload::ComponentSection { .. } => {
                    frames.push(Frame {
                        index: scope()?.component_count(),
                        ..Default::default()
                    });
                }
                Payload::End(_) => {
                    let types = scope()?;
                    let destructors = frame.finish(
                        &prefix,
                        types.component_type_count(),
                        types.component_function_count(),
                    );
                    let frame = frames.pop().unwrap();
                    if let Some(parent) = frames.last_mut() {
                        RawSection {
                            id: 4,
                            data: &frame.code,
                        }
                        .append_to_component(&mut parent.code);
                        parent.children.insert(frame.index, destructors);
                    } else {
                        return Ok(Some(Symbols {
                            bytes: frame.code,
                            prefix,
                            destructors,
                        }));
                    }
                }
                _ => {
                    if let Some((id, range)) = p.as_section() {
                        let data = bytes
                            .get(range.start as usize..range.end as usize)
                            .ok_or_else(|| format_err!("invalid component section"))?;
                        RawSection { id, data }.append_to_component(&mut frame.code);
                    }
                    match &p {
                        Payload::ModuleSection { .. } => module = true,
                        Payload::ComponentTypeSection(s) => {
                            let base = scope()?.component_type_count();
                            for (i, ty) in s.clone().into_iter().enumerate() {
                                if let ComponentType::Resource { dtor, .. } = ty? {
                                    frame.definitions.push(Source::Local(base + i as u32, dtor));
                                }
                            }
                        }
                        Payload::ComponentInstanceSection(s) => {
                            let base = scope()?.component_instance_count();
                            for (i, inst) in s.clone().into_iter().enumerate() {
                                if let ComponentInstance::Instantiate {
                                    component_index, ..
                                } = inst?
                                    && let Some(items) = frame.children.get(&component_index)
                                {
                                    ensure!(
                                        items.len() + frame.definitions.len() <= 512,
                                        "too many resource definitions"
                                    );
                                    for (j, dtor) in items.iter().enumerate() {
                                        frame.definitions.push(Source::Nested(
                                            base + i as u32,
                                            j,
                                            *dtor,
                                        ));
                                    }
                                }
                            }
                        }
                        _ => {}
                    }
                    ensure!(
                        frame.definitions.len() <= 512,
                        "too many resource definitions"
                    );
                }
            }
        }
        validator.payload(&p)?;
    }
    Err(format_err!("incomplete component"))
}

impl Owners {
    pub(crate) fn register(
        &mut self,
        store: &mut Store<Budget>,
        instance: Instance,
        name: &str,
        symbols: Symbols,
    ) -> Result<()> {
        let mut types = Vec::new();
        for (i, has_drop) in symbols.destructors.into_iter().enumerate() {
            let ty = instance
                .get_resource(&mut *store, type_name(&symbols.prefix, i).as_str())
                .ok_or_else(|| format_err!("missing live resource type"))?;
            let dtor = if has_drop {
                Some(
                    instance
                        .get_func(&mut *store, drop_name(&symbols.prefix, i).as_str())
                        .ok_or_else(|| format_err!("missing live resource destructor"))?,
                )
            } else {
                None
            };
            types.push((ty, dtor));
        }
        self.prefixes.insert(name.into(), symbols.prefix);
        self.types.extend(types);
        Ok(())
    }

    pub(crate) fn private(&self, provider: &str, name: &str) -> bool {
        self.prefixes
            .get(provider)
            .is_some_and(|p| name.starts_with(p))
    }

    pub(crate) fn bind(
        &self,
        scope: &mut LinkerInstance<'_, Budget>,
        budget: &Budget,
        name: &str,
        ty: ResourceType,
    ) -> Result<()> {
        if let Some(tag) = budget.resources.tag(ty) {
            return scope.resource(name, ty, move |mut store, rep| {
                crate::resources::release(store.data_mut(), tag, rep)
            });
        }
        let (_, dtor) = self
            .types
            .iter()
            .find(|(id, _)| *id == ty)
            .ok_or_else(|| format_err!("missing defining resource for {name}"))?;
        let dtor = *dtor;
        scope.resource(name, ty, move |mut store, rep| {
            if let Some(dtor) = dtor {
                let pending = &mut store.data_mut().drops;
                ensure!(
                    pending.len() < MAX_HANDLES,
                    "pending resource release limit reached"
                );
                pending.push_back((dtor, rep));
            }
            Ok(())
        })
    }
}

impl Host {
    pub(crate) fn flush_drops(&mut self) -> Result<()> {
        while let Some((f, rep)) = self.store.data_mut().drops.pop_front() {
            sync(&mut self.store, async |store| {
                f.call_async(store, &[Val::U32(rep)], &mut []).await
            })?;
        }
        Ok(())
    }
}
