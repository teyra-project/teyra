//! Resolve explicitly selected, already instantiated components. The same
//! Store and Func are used throughout, so a provider keeps its own state.
use crate::{Host, Imports, limits::Budget};
use std::collections::HashSet;
use wasmtime::{
    Result, bail,
    component::{
        Component, ComponentExportIndex, Func, Instance, Linker, LinkerInstance,
        types::{ComponentFunc, ComponentItem as Item},
    },
    ensure, format_err,
};

pub(super) use schedule::Contract;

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
        (required.async_() && !declared_sync) == (actual.async_() && !provided_sync)
            && required.params().eq(actual.params())
            && required.results().eq(actual.results()),
        "incompatible component function {name}"
    );
    ensure!(required.async_(), "missing live adapter for {name}");
    scope.func_new_concurrent(name, move |store, _, params, results| {
        Box::pin(async move { f.call_concurrent(store, params, results).await })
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
        if interface.is_none()
            && self
                .private
                .get(provider)
                .is_some_and(|names| names.iter().any(|n| n == name))
        {
            return None;
        }
        let index = instance.get_export_index(&mut self.store, interface, name)?;
        instance.get_func(&mut self.store, &index)
    }

    pub(super) fn connect_live(
        &mut self,
        component: &Component,
        linker: &mut Linker<Budget>,
        modules: &[String],
        grants: &Imports,
        contract: &Contract,
    ) -> Result<()> {
        if modules.is_empty() {
            return Ok(());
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
                    let mut chosen = None;
                    for &(provider, instance) in &providers {
                        if let Some(f) = self.live_func(provider, instance, None, name) {
                            ensure!(chosen.is_none(), "ambiguous component import {name}");
                            chosen = Some((provider, f));
                        }
                    }
                    if let Some((provider, f)) = chosen {
                        ensure!(
                            !grants.contains(&(String::new(), name.to_owned())),
                            "duplicate host and component import {name}"
                        );
                        let key = (String::new(), name.to_owned());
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
                                    let f = self
                                        .live_func(provider, instance, parent.as_ref(), member)
                                        .ok_or_else(|| {
                                            format_err!("missing {name}#{member} in {provider}")
                                        })?;
                                    let key = (name.to_owned(), member.to_owned());
                                    let namespace = if parent.is_some() { name } else { "" };
                                    let source = (namespace.to_owned(), member.to_owned());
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
                                Item::Type(_) => {}
                                _ => bail!(
                                    "compose {name} before loading its resource or module imports"
                                ),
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
        Ok(())
    }
}

mod schedule;

#[cfg(test)]
mod tests;
