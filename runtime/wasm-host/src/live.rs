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

// A concurrent host import switches the whole Wasmtime store to async-only
// invocation. A synchronous live import needs a genuine nested sync call.
// Reject a conflicting link before instantiation changes the existing store.
#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub(super) enum Mode {
    #[default]
    Unlinked,
    Sync,
    Async,
}
impl Mode {
    fn add(&mut self, ty: &ComponentFunc, provider: &str, name: &str) -> Result<()> {
        let mode = if ty.async_() { Self::Async } else { Self::Sync };
        self.check(mode)
            .map_err(|e| format_err!("mixed imports in one component at {provider}#{name}. {e}"))?;
        *self = mode;
        Ok(())
    }
    pub fn check(self, mode: Self) -> Result<()> {
        let (existing, requested) = match (self, mode) {
            (Self::Sync, Self::Async) => ("synchronous", "asynchronous"),
            (Self::Async, Self::Sync) => ("asynchronous", "synchronous"),
            _ => return Ok(()),
        };
        bail!(
            "Wasmtime 52 cannot add {requested} imports to {existing} live links. \
             Use compose before loading a mixed graph or separate hosts for independent clients"
        )
    }
}

fn signature(wanted: &ComponentFunc, provided: &ComponentFunc) -> bool {
    wanted.async_() == provided.async_()
        && wanted.params().eq(provided.params())
        && wanted.results().eq(provided.results())
}

fn forward(
    scope: &mut LinkerInstance<'_, Budget>,
    name: &str,
    required: &ComponentFunc,
    actual: &ComponentFunc,
    f: Func,
) -> Result<()> {
    ensure!(
        signature(required, actual),
        "incompatible component function {name}"
    );
    // Wasmtime checks the WIT async flag against the host function kind.
    // func_new_async keeps an exclusive store while waiting, so it cannot
    // drive a nested call_concurrent. A sync task cannot suspend for it either.
    if !required.async_() {
        return scope.func_new(name, move |store, _, params, results| {
            f.call(store, params, results)
        });
    }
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
    ) -> Result<Mode> {
        let mut mode = Mode::Unlinked;
        if modules.is_empty() {
            return Ok(mode);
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
                        mode.add(&ty, provider, name)?;
                        forward(&mut linker.root(), name, &ty, &f.ty(&self.store), f)?;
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
                                    mode.add(&ty, provider, member)?;
                                    forward(&mut scope, member, &ty, &f.ty(&self.store), f)?;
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
        self.mode
            .check(mode)
            .map_err(|e| format_err!("incompatible client for the current store. {e}"))?;
        Ok(mode)
    }
}

#[cfg(test)]
mod tests;
