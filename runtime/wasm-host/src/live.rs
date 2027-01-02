//! Resolve explicitly selected, already instantiated components. The same
//! Store and Func are used throughout, so a provider keeps its own state.
use crate::{Host, Imports, limits::Budget};
use std::collections::HashSet;
use wasmtime::{
    AsContextMut, Result, bail,
    component::{
        Component, ComponentExportIndex, Func, Instance, Linker, LinkerInstance, Val,
        types::{ComponentFunc, ComponentItem as Item},
    },
    ensure, format_err,
};

pub(super) use schedule::Contract;

pub(crate) mod owners;

#[derive(Default)]
pub(crate) struct Links(Vec<((String, String), ComponentFunc)>);

impl Links {
    pub(crate) fn validate(
        &self,
        linker: &Linker<Budget>,
        component: &Component,
        engine: &wasmtime::Engine,
    ) -> Result<()> {
        if self.0.is_empty() {
            return Ok(());
        }
        // Resolve abstract resource parameters to their nominal types before
        // checking the entire function signature, including nested containers.
        let signature = linker.substituted_component_type(component)?;
        for ((interface, name), actual) in &self.0 {
            let item = if interface.is_empty() {
                signature.get_import(engine, name).map(|i| i.ty)
            } else if let Some(Item::ComponentInstance(i)) =
                signature.get_import(engine, interface).map(|i| i.ty)
            {
                i.get_export(engine, name).map(|i| i.ty)
            } else {
                None
            };
            let Some(Item::ComponentFunc(required)) = item else {
                bail!("missing live function {name}")
            };
            ensure!(
                required.params().eq(actual.params()) && required.results().eq(actual.results()),
                "incompatible component function {name}"
            );
        }
        Ok(())
    }
}

fn forward(
    scope: &mut LinkerInstance<'_, Budget>,
    name: &str,
    required: &ComponentFunc,
    actual: &ComponentFunc,
    declared_sync: bool,
    provided_sync: bool,
    f: Func,
) -> Result<()> {
    ensure!(
        (required.async_() && !declared_sync) == (actual.async_() && !provided_sync),
        "incompatible component function {name}"
    );
    ensure!(required.async_(), "missing live adapter for {name}");
    scope.func_new_concurrent(name, move |store, _, params, results| {
        Box::pin(async move {
            let call = async {
                while let Some((drop, rep)) =
                    store.with(|mut access| access.as_context_mut().data_mut().drops.pop_front())
                {
                    drop.call_concurrent(store, &[Val::U32(rep)], &mut [])
                        .await?;
                }
                f.call_concurrent(store, params, results).await
            }
            .await;
            store.with(|mut access| {
                for v in params {
                    crate::component::finish_input(&mut access.as_context_mut(), v, false)?;
                }
                Ok::<(), wasmtime::Error>(())
            })?;
            call
        })
    })
}

impl Host {
    fn live_func(
        &mut self,
        provider: &str,
        instance: Instance,
        interface: Option<&ComponentExportIndex>,
        name: &str,
    ) -> Option<Func> {
        if self.owners.private(provider, name) {
            return None;
        }
        let internal = match self.names.get(provider) {
            Some(names) => names.internal(name)?,
            None => std::borrow::Cow::Borrowed(name),
        };
        let index = instance.get_export_index(&mut self.store, interface, &internal)?;
        instance.get_func(&mut self.store, &index)
    }

    pub(super) fn connect_live(
        &mut self,
        component: &Component,
        linker: &mut Linker<Budget>,
        modules: &[String],
        grants: &Imports,
        contract: &Contract,
    ) -> Result<Links> {
        let mut links = Links::default();
        if modules.is_empty() {
            return Ok(links);
        }
        let mut providers = Vec::new();
        let mut unique = HashSet::new();
        for name in modules {
            ensure!(unique.insert(name), "duplicate component dependency {name}");
            let instance = self
                .components
                .get(name)
                .copied()
                .ok_or_else(|| format_err!("unknown component dependency {name}"))?;
            providers.push((name.as_str(), instance));
        }
        let mut used = HashSet::new();
        let engine = self.engine.clone();
        for (name, import) in component.component_type().imports(&engine) {
            match import.ty {
                Item::ComponentFunc(ty) => {
                    let public = contract.names.public(name);
                    let mut chosen = None;
                    for &(provider, instance) in &providers {
                        if let Some(f) = self.live_func(provider, instance, None, &public) {
                            ensure!(chosen.is_none(), "ambiguous component import {name}");
                            chosen = Some((provider, f));
                        }
                    }
                    if let Some((provider, f)) = chosen {
                        ensure!(
                            !grants.contains(&(String::new(), public.to_string())),
                            "duplicate host and component import {name}"
                        );
                        let key = (String::new(), public.into_owned());
                        links
                            .0
                            .push(((String::new(), name.to_owned()), f.ty(&self.store)));
                        forward(
                            &mut linker.root(),
                            name,
                            &ty,
                            &f.ty(&self.store),
                            contract.inputs.contains(&key),
                            self.sync_exports
                                .get(provider)
                                .is_some_and(|set| set.contains(&key)),
                            f,
                        )?;
                        used.insert(provider);
                    }
                }
                Item::Resource(_) => {
                    let mut chosen = None;
                    for &(provider, instance) in &providers {
                        if !self.owners.private(provider, name)
                            && let Some(ty) = instance.get_resource(&mut self.store, name)
                        {
                            ensure!(chosen.is_none(), "ambiguous component resource {name}");
                            chosen = Some((provider, ty));
                        }
                    }
                    if let Some((provider, ty)) = chosen {
                        self.owners
                            .bind(&mut linker.root(), self.store.data(), name, ty)?;
                        used.insert(provider);
                    }
                }
                Item::ComponentInstance(ty) => {
                    // A named interface selects a whole interface from one
                    // provider. Do not silently mix callbacks from other
                    // providers with a partially matching implementation.
                    let mut chosen = None;
                    for &(provider, instance) in &providers {
                        let parent = match instance.get_export(&mut self.store, None, name) {
                            Some((Item::ComponentInstance(_), index)) => Some(index),
                            _ if name == provider => None,
                            _ => continue,
                        };
                        ensure!(chosen.is_none(), "ambiguous component interface {name}");
                        chosen = Some((provider, instance, parent));
                    }
                    if let Some((provider, instance, parent)) = chosen {
                        ensure!(
                            !grants.iter().any(|(ns, _)| ns == name),
                            "duplicate host and component interface {name}"
                        );
                        let mut scope = linker.instance(name)?;
                        for (member, field) in ty.exports(&engine) {
                            match field.ty {
                                Item::ComponentFunc(ty) => {
                                    let public = contract.names.public(member);
                                    let f = self
                                        .live_func(provider, instance, parent.as_ref(), &public)
                                        .ok_or_else(|| {
                                            format_err!("missing {name}#{member} in {provider}")
                                        })?;
                                    let key = (name.to_owned(), public.into_owned());
                                    let namespace = if parent.is_some() { name } else { "" };
                                    let source = (namespace.to_owned(), key.1.clone());
                                    links.0.push((
                                        (name.to_owned(), member.to_owned()),
                                        f.ty(&self.store),
                                    ));
                                    forward(
                                        &mut scope,
                                        member,
                                        &ty,
                                        &f.ty(&self.store),
                                        contract.inputs.contains(&key),
                                        self.sync_exports
                                            .get(provider)
                                            .is_some_and(|set| set.contains(&source)),
                                        f,
                                    )?;
                                }
                                Item::Resource(_) => {
                                    ensure!(
                                        !self.owners.private(provider, member),
                                        "private resource"
                                    );
                                    let ty = instance
                                        .get_export_index(&mut self.store, parent.as_ref(), member)
                                        .and_then(|i| instance.get_resource(&mut self.store, &i))
                                        .ok_or_else(|| {
                                            format_err!("missing {name}#{member} in {provider}")
                                        })?;
                                    self.owners
                                        .bind(&mut scope, self.store.data(), member, ty)?;
                                }
                                Item::Type(_) => {}
                                _ => {
                                    bail!("compose {name} before loading its nested module imports")
                                }
                            }
                        }
                        used.insert(provider);
                    }
                }
                _ => {}
            }
        }
        for (provider, _) in providers {
            ensure!(
                used.contains(provider),
                "unused component dependency {provider}"
            );
        }
        Ok(links)
    }
}

pub(crate) mod names;
mod schedule;

#[cfg(test)]
mod tests;
