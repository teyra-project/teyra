use crate::tasks::sync;
use crate::{
    Budget, Host, Imports, Reply, callback,
    values::{Handles, Transfers},
};
use serde_json::Value as Json;
use wasmtime::{
    AsContextMut, Result,
    component::{
        Component, Instance, Linker, Type, Val,
        types::{ComponentFunc, ComponentItem},
    },
    ensure, format_err,
};

fn invoke(
    mut store: wasmtime::StoreContextMut<'_, Budget>,
    key: &(String, String),
    ty: &ComponentFunc,
    args: &[Val],
    out: &mut [Val],
) -> Result<()> {
    // Stage the entire argument tree before publishing any tokens. A malformed
    // reply cannot consume a prefix of the requested transfers.
    let mut staged = Handles::default();
    let mut count = 0;
    let input = args
        .iter()
        .zip(ty.params())
        .map(|(arg, (_, t))| staged.lift(arg, &mut count, 0, Some(t)))
        .collect::<Result<Vec<_>>>();
    let mut input = match input {
        Ok(input) => input,
        Err(e) => {
            // Lift never moves the original. Walk past the failing field too.
            for arg in args {
                finish_input(&mut store, arg, true)?;
            }
            return Err(e);
        }
    };
    let mut published = Vec::new();
    let mut created = Vec::new();
    let result = (|| -> Result<()> {
        ensure!(
            store.data().handles.count() + staged.live.len() <= crate::limits::MAX_HANDLES,
            "too many live component handles"
        );
        crate::resources::identify(&mut store, &mut staged.live, &mut input)?;
        let data = store.data_mut();
        published.extend(staged.live.keys().copied());
        data.handles.live.extend(staged.live.drain());
        let values = callback(data, &key.0, &key.1, input)?;
        ensure!(
            values.len() == out.len(),
            "wrong host component result count"
        );
        let mut registry = std::mem::take(&mut data.handles);
        let decoded = (|| -> Result<()> {
            let mut create = |ty, rep| {
                let r = crate::resources::create(&mut store, ty, rep)?;
                created.push(r);
                Ok(Val::Resource(r))
            };
            let mut transfers = Transfers::creating(&mut create);
            for ((slot, value), t) in out.iter_mut().zip(values).zip(ty.results()) {
                *slot = registry.lower(&t, &value, &mut transfers, 0)?;
            }
            registry.move_into_call(transfers);
            Ok(())
        })();
        store.data_mut().handles = registry;
        decoded
    })();
    for id in published {
        let live = &mut store.data_mut().handles.live;
        if result.is_err() || matches!(live.get(&id), Some((_, Type::Borrow(_)))) {
            if let Some(v) = live.remove(&id) {
                staged.live.insert(id, v);
            }
        }
    }
    for (v, _) in staged.live.into_values() {
        finish_input(&mut store, &v, true)?;
    }
    if result.is_err() {
        store
            .data_mut()
            .discard
            .extend(created.into_iter().map(Val::Resource));
    }
    result
}

pub(crate) fn finish_input(
    store: &mut wasmtime::StoreContextMut<'_, Budget>,
    value: &Val,
    failed: bool,
) -> Result<()> {
    match value {
        Val::Resource(r) if !r.owned() => r.drop_borrow(store.as_context_mut())?,
        Val::Resource(_) | Val::Future(_) | Val::Stream(_) if failed => {
            // Do not re-enter a guest's destructor from inside its callback.
            store.data_mut().discard.push(value.clone());
        }
        Val::Tuple(items) | Val::List(items) | Val::FixedLengthList(items) => {
            for v in items {
                finish_input(store, v, failed)?;
            }
        }
        Val::Record(fields) => {
            for (_, v) in fields {
                finish_input(store, v, failed)?;
            }
        }
        Val::Map(entries) => {
            for (k, v) in entries {
                finish_input(store, k, failed)?;
                finish_input(store, v, failed)?;
            }
        }
        Val::Option(Some(v))
        | Val::Variant(_, Some(v))
        | Val::Result(Ok(Some(v)))
        | Val::Result(Err(Some(v))) => finish_input(store, v, failed)?,
        _ => {}
    }
    Ok(())
}

impl Host {
    pub(super) fn load_component(
        &mut self,
        name: &str,
        bytes: &[u8],
        bindings: &Imports,
        modules: &[String],
    ) -> Result<()> {
        let owners = crate::live::owners::extend(bytes)?;
        let bytes = owners.as_ref().map_or(bytes, |o| &o.bytes);
        let contract = crate::live::Contract::prepare(bytes, modules, bindings)?;
        let component =
            Component::from_binary(&self.engine, contract.execution.as_deref().unwrap_or(bytes))?;
        let mut linker = Linker::new(&self.engine);
        let links = self.connect_live(&component, &mut linker, modules, bindings, &contract)?;
        // Group functions in the same instance. Register no ambient WASI
        // context, filesystem, inherited environment or network access.
        let mut bindings = bindings.iter().peekable();
        while let Some((namespace, _)) = bindings.peek().copied() {
            let mut scope = if namespace.is_empty() {
                linker.root()
            } else {
                linker.instance(namespace)?
            };
            while let Some((interface, function)) = bindings.next_if(|(i, _)| i == namespace) {
                let key = (interface.clone(), function.clone());
                let resource = function.strip_prefix(crate::bindings::RESOURCE_DROP);
                let internal = contract
                    .names
                    .internal(function)
                    .ok_or_else(|| format_err!("unknown host grant"))?;
                let member = resource.unwrap_or(&internal);
                let signature = component.component_type();
                let ty = if namespace.is_empty() {
                    signature.get_import(&self.engine, member).map(|v| v.ty)
                } else if let Some(ComponentItem::ComponentInstance(i)) =
                    signature.get_import(&self.engine, namespace).map(|v| v.ty)
                {
                    i.get_export(&self.engine, member).map(|v| v.ty)
                } else {
                    None
                };
                if let Some(name) = resource {
                    ensure!(
                        matches!(ty, Some(ComponentItem::Resource(_))),
                        "no resource {namespace}#{name} for host grant"
                    );
                    let tag = self.store.data_mut().resources.declare(&key)?;
                    scope.resource(
                        name,
                        wasmtime::component::ResourceType::host_dynamic(tag),
                        move |mut store, rep| crate::resources::release(store.data_mut(), tag, rep),
                    )?;
                    continue;
                }
                let Some(ComponentItem::ComponentFunc(ty)) = ty else {
                    return Err(format_err!(
                        "no component import {namespace}#{function} for host grant"
                    ));
                };
                if ty.async_() {
                    scope.func_new_concurrent(&internal, move |store, ty, args, out| {
                        let result = store.with(|mut access| {
                            invoke(access.as_context_mut(), &key, &ty, args, out)
                        });
                        Box::pin(std::future::ready(result))
                    })?;
                } else {
                    scope.func_new(&internal, move |store, ty, args, out| {
                        invoke(store, &key, &ty, args, out)
                    })?;
                }
            }
        }
        links.validate(&linker, &component, &self.engine)?;
        let pre = linker.instantiate_pre(&component)?;
        let instance = sync(&mut self.store, async |store| {
            pre.instantiate_async(store).await
        })?;
        if let Some(symbols) = owners {
            self.owners
                .register(&mut self.store, instance, name, symbols)?;
        }
        if contract.execution.is_some() {
            self.names.insert(name.into(), contract.names);
            self.sync_exports.insert(name.into(), contract.outputs);
        }
        self.components.insert(name.into(), instance);
        Ok(())
    }

    pub(super) fn call_component(
        &mut self,
        instance: Instance,
        interface: &str,
        name: &str,
        args: &[Json],
        op: &str,
    ) -> Result<Reply> {
        let wave = op == "wave";
        let parent = if interface.is_empty() {
            None
        } else {
            Some(
                instance
                    .get_export_index(&mut self.store, None, interface)
                    .ok_or_else(|| format_err!("missing component interface {interface}"))?,
            )
        };
        let index = instance
            .get_export_index(&mut self.store, parent.as_ref(), name)
            .ok_or_else(|| format_err!("missing component export {name}"))?;
        let func = instance
            .get_func(&mut self.store, &index)
            .ok_or_else(|| format_err!("component export {name} is not a function"))?;
        let ty = func.ty(&self.store);
        ensure!(
            ty.params().len() == args.len(),
            "wrong argument count for {name}"
        );
        if wave {
            ensure!(
                !ty.results().any(|v| crate::values::needs_store(&v))
                    && !ty.params().any(|(_, v)| crate::values::needs_store(&v)),
                "WAVE cannot transfer component handles; use call"
            );
        }
        let mut transfers = Transfers::default();
        let mut params = Vec::new();
        for ((arg, ty), input) in ty.params().zip(args) {
            let value = if wave {
                Val::from_wave(
                    &ty,
                    input
                        .as_str()
                        .ok_or_else(|| format_err!("WAVE requires text arguments"))?,
                )
            } else {
                self.handles().lower(&ty, input, &mut transfers, 0)
            };
            params.push(value.map_err(|e| format_err!("{name}({arg}): {e:#}"))?);
        }
        if op == "start" {
            return self.start_task(func, params, transfers, ty.results().collect());
        }
        let handles = self.handles_mut();
        handles.in_call = handles.move_into_call(transfers);
        let mut results = vec![Val::Bool(false); ty.results().len()];
        // Wasmtime 52 runs canonical post-return as part of a successful
        // call. It also drives async exports until completion or idle.
        let result = sync(&mut self.store, async |store| {
            func.call_async(store, &params, &mut results).await
        });
        self.handles_mut().in_call.clear();
        result?;
        Ok(Reply::Json(self.lift_results(
            results,
            ty.results(),
            wave,
        )?))
    }

    pub(super) fn lift_results(
        &mut self,
        results: Vec<Val>,
        types: impl Iterator<Item = Type>,
        wave: bool,
    ) -> Result<Json> {
        let mut staged = Handles::default();
        let mut complete = false;
        let lifted = (|| -> Result<_> {
            let mut count = 0;
            let mut json = Vec::new();
            for (value, result_ty) in results.iter().zip(types) {
                json.push(if wave {
                    Json::String(value.to_wave()?)
                } else {
                    staged.lift(value, &mut count, 0, Some(result_ty))?
                });
            }
            ensure!(
                self.handles().count() + staged.live.len() <= crate::limits::MAX_HANDLES,
                "too many live component handles"
            );
            complete = true;
            crate::resources::identify(
                &mut self.store.as_context_mut(),
                &mut staged.live,
                &mut json,
            )?;
            let reply = Json::Array(json);
            ensure!(
                staged.live.is_empty()
                    || serde_json::to_vec(&reply)
                        .map_err(|e| format_err!("{e}"))?
                        .len()
                        <= crate::limits::MAX_REQUEST - 128,
                "Wasm result exceeds the transfer limit"
            );
            Ok(reply)
        })();
        match lifted {
            Ok(reply) => {
                self.handles_mut().live.extend(staged.live);
                Ok(reply)
            }
            Err(e) => {
                if complete {
                    for (value, _) in staged.live.into_values() {
                        crate::values::dispose(&mut self.store, value);
                    }
                } else {
                    for value in results {
                        crate::values::dispose(&mut self.store, value);
                    }
                }
                Err(e)
            }
        }
    }
}
