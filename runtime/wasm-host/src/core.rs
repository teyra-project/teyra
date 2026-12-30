use crate::{
    Host, Imports, Reply, callback, field,
    limits::{MAX_TRANSFER, number},
    values::{float, real},
};
use serde_json::{Value as Json, json};
use wasmtime::{
    ExternType, Instance, Linker, Module, Result, Val, ValType, bail, ensure, format_err,
};

fn lower(ty: &ValType, value: &Json) -> Result<Val> {
    let signed = || {
        value
            .as_i64()
            .ok_or_else(|| format_err!("expected an integer"))
    };
    Ok(match ty {
        ValType::I32 => {
            let n = signed()?;
            ensure!(
                (i32::MIN as i64..=u32::MAX as i64).contains(&n),
                "integer outside i32 lane"
            );
            Val::I32(n as i32)
        }
        ValType::I64 => Val::I64(match value.as_u64() {
            Some(n) => n as i64,
            None => signed()?,
        }),
        ValType::F32 => Val::F32((float(value)? as f32).to_bits()),
        ValType::F64 => Val::F64(float(value)?.to_bits()),
        ValType::V128 => {
            let bytes = value
                .as_array()
                .ok_or_else(|| format_err!("expected 16 little-endian bytes"))?;
            ensure!(bytes.len() == 16, "expected exactly 16 vector bytes");
            let mut bits = [0; 16];
            for (index, n) in bytes.iter().enumerate() {
                bits[index] = n
                    .as_u64()
                    .and_then(|n| n.try_into().ok())
                    .ok_or_else(|| format_err!("invalid vector byte"))?;
            }
            Val::V128(u128::from_le_bytes(bits).into())
        }
        _ => bail!("reference-valued core imports and exports are not host data"),
    })
}

fn lift(value: &Val) -> Result<Json> {
    Ok(match *value {
        Val::I32(n) => json!(n),
        Val::I64(n) => json!(n),
        Val::F32(bits) => real(f32::from_bits(bits) as f64),
        Val::F64(bits) => real(f64::from_bits(bits)),
        Val::V128(bits) => json!(bits.as_u128().to_le_bytes()),
        _ => bail!("unsupported core result type"),
    })
}

impl Host {
    pub(super) fn load_core(
        &mut self,
        name: &str,
        bytes: &[u8],
        bindings: &Imports,
        modules: &[String],
    ) -> Result<()> {
        let module = Module::from_binary(&self.engine, bytes)?;
        let mut linker = Linker::new(&self.engine);
        for dependency in modules {
            let instance = self
                .core
                .get(dependency)
                .ok_or_else(|| format_err!("unknown module {dependency}"))?;
            linker.instance(&mut self.store, dependency, *instance)?;
        }
        let mut requested = bindings.clone();
        for import in module.imports() {
            let namespace = import.module();
            let field = import.name();
            if !requested.remove(&(namespace.into(), field.into())) {
                continue;
            }
            let ExternType::Func(ty) = import.ty() else {
                bail!("only functions can use a host callback")
            };
            let key = (namespace.to_string(), field.to_string());
            let results: Vec<_> = ty.results().collect();
            linker.func_new(namespace, field, ty, move |mut store, args, out| {
                let data = args.iter().map(lift).collect::<Result<_>>()?;
                let returned = callback(store.data_mut(), &key.0, &key.1, data)?;
                ensure!(returned.len() == out.len(), "wrong number of host results");
                for ((slot, v), t) in out.iter_mut().zip(returned).zip(&results) {
                    *slot = lower(t, &v)?;
                }
                Ok(())
            })?;
        }
        ensure!(
            requested.is_empty(),
            "host import is not used by this module"
        );
        let instance = if self.mode == crate::live::Mode::Async {
            crate::tasks::sync(&mut self.store, async |store| {
                linker.instantiate_async(store, &module).await
            })?
        } else {
            linker.instantiate(&mut self.store, &module)?
        };
        self.core.insert(name.into(), instance);
        Ok(())
    }

    pub(super) fn call_core(
        &mut self,
        instance: Instance,
        name: &str,
        args: &[Json],
    ) -> Result<Reply> {
        let func = instance
            .get_func(&mut self.store, name)
            .ok_or_else(|| format_err!("unknown function {name}"))?;
        let ty = func.ty(&self.store);
        ensure!(
            ty.params().len() == args.len(),
            "wrong number of core arguments"
        );
        let params = ty
            .params()
            .zip(args)
            .map(|(t, v)| lower(&t, v))
            .collect::<Result<Vec<_>>>()?;
        let mut results = vec![Val::I32(0); ty.results().len()];
        if self.mode == crate::live::Mode::Async {
            crate::tasks::sync(&mut self.store, async |store| {
                func.call_async(store, &params, &mut results).await
            })?;
        } else {
            func.call(&mut self.store, &params, &mut results)?;
        }
        Ok(Reply::Json(Json::Array(
            results.iter().map(lift).collect::<Result<_>>()?,
        )))
    }

    pub(super) fn memory(
        &mut self,
        name: &str,
        op: &str,
        query: &Json,
        bytes: &[u8],
    ) -> Result<Reply> {
        let instance = self
            .core
            .get(name)
            .ok_or_else(|| format_err!("expected a loaded core module"))?;
        let key = field(query, "memory")?;
        let memory = instance
            .get_memory(&mut self.store, key)
            .ok_or_else(|| format_err!("memory {key} is private or missing"))?;
        let offset = number(query, "offset", 0, u32::MAX as u64)? as usize;
        Ok(match op {
            "pages" => Reply::Json(json!(memory.size(&self.store))),
            "grow" => Reply::Json(json!(
                memory.grow(&mut self.store, number(query, "pages", 0, 65536)?)?
            )),
            "read" => {
                let len = number(query, "length", 0, MAX_TRANSFER as u64)? as usize;
                ensure!(
                    offset.saturating_add(len) <= memory.data_size(&self.store),
                    "read outside guest memory"
                );
                let mut buf = vec![0; len];
                memory
                    .read(&self.store, offset, &mut buf)
                    .map_err(|_| format_err!("read outside guest memory"))?;
                Reply::Bytes(buf)
            }
            "write" => {
                memory
                    .write(&mut self.store, offset, bytes)
                    .map_err(|_| format_err!("write outside guest memory"))?;
                Reply::Json(Json::Null)
            }
            _ => bail!("unknown memory operation"),
        })
    }
}
