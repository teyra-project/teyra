//! Explicit host-defined WIT resources. Resource ids belong to the application,
//! never to Wasmtime's guest handle table. Ids are unique per nominal type
//! until the application receives the corresponding drop notification.
#[cfg(test)]
mod tests;

use crate::{Budget, callback, limits::MAX_HANDLES};
use serde_json::{Value as Json, json};
use std::collections::{HashMap, HashSet};
use wasmtime::{
    Result, StoreContextMut,
    component::{ResourceAny, ResourceDynamic, ResourceType, Val},
    ensure, format_err,
};

#[derive(Default)]
pub struct Resources {
    names: Vec<(String, String)>,
    active: HashSet<(u32, u32)>,
}

impl Resources {
    pub fn declare(&mut self, key: &(String, String)) -> Result<u32> {
        if let Some(i) = self.names.iter().position(|k| k == key) {
            return Ok(i as u32);
        }
        ensure!(self.names.len() < 512, "too many host resource types");
        let id = self.names.len() as u32;
        self.names.push(key.clone());
        Ok(id)
    }

    pub fn tag(&self, ty: ResourceType) -> Option<u32> {
        (0..self.names.len() as u32).find(|i| ResourceType::host_dynamic(*i) == ty)
    }
}

pub fn create(
    store: &mut StoreContextMut<'_, Budget>,
    ty: ResourceType,
    rep: u32,
) -> Result<ResourceAny> {
    let registry = &mut store.data_mut().resources;
    let tag = registry
        .tag(ty)
        .ok_or_else(|| format_err!("only a declared host resource can be created"))?;
    ensure!(
        registry.active.len() < MAX_HANDLES,
        "too many active host resources"
    );
    ensure!(
        registry.active.insert((tag, rep)),
        "duplicate host resource id"
    );
    match ResourceDynamic::new_own(rep, tag).try_into_resource_any(&mut *store) {
        Ok(r) => Ok(r),
        Err(e) => {
            store.data_mut().resources.active.remove(&(tag, rep));
            Err(e)
        }
    }
}

pub fn release(data: &mut Budget, tag: u32, rep: u32) -> Result<()> {
    ensure!(
        data.resources.active.remove(&(tag, rep)),
        "invalid host resource id"
    );
    let (namespace, name) = data.resources.names[tag as usize].clone();
    let out = callback(data, &namespace, &name, vec![json!(rep)])?;
    ensure!(out.is_empty(), "host resource destructor takes no result");
    Ok(())
}

// Only application-defined types can reveal their application-chosen id. A
// guest resource stays opaque, even if another interface uses the same name.
pub fn identify(
    store: &mut StoreContextMut<'_, Budget>,
    values: &mut HashMap<u64, (Val, wasmtime::component::Type)>,
    input: &mut [Json],
) -> Result<()> {
    if store.data().resources.names.is_empty() || values.is_empty() {
        return Ok(());
    }
    let mut ids = HashMap::new();
    for (id, (val, _)) in values {
        if let Val::Resource(r) = val
            && store.data().resources.tag(r.ty()).is_some()
        {
            let resource = r.try_into_resource_dynamic(&mut *store)?;
            let rep = resource.rep();
            let tag = resource.ty();
            *r = resource.try_into_resource_any(&mut *store)?;
            ensure!(
                store.data().resources.active.contains(&(tag, rep)),
                "expired host resource"
            );
            ids.insert(*id, rep);
        }
    }
    if !ids.is_empty() {
        for value in input {
            label(value, &ids);
        }
    }
    Ok(())
}

fn label(value: &mut Json, ids: &HashMap<u64, u32>) {
    match value {
        Json::Object(obj) => {
            if let Some(id) = obj.get("$handle").and_then(Json::as_u64) {
                if let Some(rep) = ids.get(&id) {
                    obj.insert("id".into(), json!(rep));
                }
            } else {
                for v in obj.values_mut() {
                    label(v, ids);
                }
            }
        }
        Json::Array(items) => {
            for v in items {
                label(v, ids);
            }
        }
        _ => {}
    }
}

pub fn release_host(store: &mut wasmtime::Store<Budget>, resource: ResourceAny) -> Result<bool> {
    if store.data().resources.tag(resource.ty()).is_none() {
        return Ok(false);
    }
    let host = resource.try_into_resource_dynamic(&mut *store)?;
    if host.owned() {
        release(store.data_mut(), host.ty(), host.rep())?;
    }
    Ok(true)
}
