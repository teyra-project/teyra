use crate::tasks::sync;
use crate::{
    Host, Imports, Reply, callback,
    values::{Handles, Transfers},
};
use serde_json::Value as Json;
use wasmtime::{
    Result,
    component::{Component, Instance, Linker, Type, Val},
    ensure, format_err,
};

impl Host {
    pub(super) fn load_component(
        &mut self,
        name: &str,
        bytes: &[u8],
        bindings: &Imports,
    ) -> Result<()> {
        let extension = crate::relays::extend(bytes)?;
        let component = Component::from_binary(
            &self.engine,
            extension.as_ref().map_or(bytes, |ext| &ext.bytes),
        )?;
        let mut linker = Linker::new(&self.engine);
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
                scope.func_new(function, move |mut context, ty, args, out| {
                    let mut plain = Handles::default();
                    let mut count = 0;
                    let input = args
                        .iter()
                        .map(|arg| plain.lift(arg, &mut count, 0, None))
                        .collect::<Result<_>>()?;
                    let values = callback(context.data_mut(), &key.0, &key.1, input)?;
                    ensure!(
                        values.len() == out.len(),
                        "wrong host component result count"
                    );
                    let mut transfers = Transfers::default();
                    for ((slot, value), ty) in out.iter_mut().zip(values).zip(ty.results()) {
                        *slot = plain.lower(&ty, &value, &mut transfers, 0)?;
                    }
                    Ok(())
                })?;
            }
        }
        let instance = sync(&mut self.store, async |store| {
            linker.instantiate_async(store, &component).await
        })?;
        if let Some(ext) = extension {
            self.relays
                .register(&mut self.store, instance, &ext.private)?;
            self.private.insert(name.into(), ext.private);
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
                self.handles.lower(&ty, input, &mut transfers, 0)
            };
            params.push(value.map_err(|e| format_err!("{name}({arg}): {e:#}"))?);
        }
        if op == "start" {
            return self.start_task(func, params, transfers, ty.results().collect());
        }
        self.handles.move_into_call(transfers);
        let mut results = vec![Val::Bool(false); ty.results().len()];
        // Wasmtime 52 runs canonical post-return as part of a successful
        // call. It also drives async exports until completion or idle.
        sync(&mut self.store, async |store| {
            func.call_async(store, &params, &mut results).await
        })?;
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
                self.handles.count() + staged.live.len() <= crate::limits::MAX_HANDLES,
                "too many live component handles"
            );
            let reply = Json::Array(json);
            ensure!(
                staged.live.is_empty()
                    || serde_json::to_vec(&reply)
                        .map_err(|e| format_err!("{e}"))?
                        .len()
                        <= crate::limits::MAX_REQUEST - 64,
                "Wasm result exceeds the transfer limit"
            );
            Ok(reply)
        })();
        match lifted {
            Ok(reply) => {
                self.handles.live.extend(staged.live);
                Ok(reply)
            }
            Err(e) => {
                for value in results {
                    crate::values::dispose(&mut self.store, value);
                }
                Err(e)
            }
        }
    }
}
