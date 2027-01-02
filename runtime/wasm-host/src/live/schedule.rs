//! Wasmtime 52 requires a concurrent import to have an async function type.
//! A sync canonical lowering still waits for the result. Give the private
//! execution copy schedulable tasks without changing the guest's core ABI.
use crate::Imports;
use std::convert::Infallible;
use wasm_encoder::{
    Component, ComponentFuncTypeEncoder, RawSection,
    reencode::{Error, Reencode, ReencodeComponent, component_utils},
};
use wasmparser::{ComponentFuncType, Parser};
use wasmparser::{Payload, Validator, WasmFeatures, component_types::ComponentEntityType as Item};
use wasmtime::{Result, format_err};

struct Schedule;

impl Reencode for Schedule {
    type Error = Infallible;
}

impl ReencodeComponent for Schedule {
    fn parse_component_func_type(
        &mut self,
        dst: ComponentFuncTypeEncoder<'_>,
        mut ty: ComponentFuncType<'_>,
    ) -> Result<(), Error<Self::Error>> {
        ty.async_ = true;
        component_utils::parse_component_func_type(self, dst, ty)
    }

    fn parse_component_submodule(
        &mut self,
        dst: &mut Component,
        _: Parser,
        module: &[u8],
    ) -> Result<(), Error<Self::Error>> {
        dst.section(&RawSection {
            id: 1,
            data: module,
        });
        Ok(())
    }
}

fn scheduled(bytes: &[u8]) -> Result<Vec<u8>> {
    let mut out = Component::new();
    Schedule
        .parse_component(&mut out, Parser::new(0), bytes)
        .map_err(|e| format_err!("live imports: {e}"))?;
    Ok(out.finish())
}

/// Keep the public contract separate from the execution types. An ordinary
/// import cannot be satisfied by an async export, including across a chain of
/// clients with the same parameter/result shape.
#[derive(Default)]
pub(crate) struct Contract {
    pub names: super::names::Names,
    pub inputs: Imports,
    pub outputs: Imports,
    pub execution: Option<Vec<u8>>,
}

impl Contract {
    pub fn prepare(bytes: &[u8], modules: &[String], grants: &Imports) -> Result<Self> {
        let mut result = Self::default();
        if modules.is_empty() {
            return Ok(result);
        }
        // Validate *before* adapting anything. In particular, an invalid async
        // canonical lower must not become valid by changing a type flag.
        let features = WasmFeatures::default()
            | WasmFeatures::CM_ERROR_CONTEXT
            | WasmFeatures::CM_FIXED_LENGTH_LISTS;
        let types = Validator::new_with_features(features).validate_all(bytes)?;
        let t = types.as_ref();
        let record = |set: &mut Imports, name: &str, ty: Item| match ty {
            Item::Func(id) if !t[id].async_ => {
                set.insert((String::new(), name.to_owned()));
            }
            Item::Instance(id) => {
                for (key, field) in &t[id].exports {
                    if let Item::Func(f) = field.ty
                        && !t[f].async_
                    {
                        set.insert((name.to_owned(), key.to_string()));
                    }
                }
            }
            _ => {}
        };
        let mut depth = 0;
        for p in Parser::new(0).parse_all(bytes) {
            match p? {
                Payload::ComponentSection { .. } | Payload::ModuleSection { .. } => depth += 1,
                Payload::End(_) if depth != 0 => depth -= 1,
                Payload::ComponentImportSection(s) if depth == 0 => {
                    for row in s {
                        let name = row?.name.name;
                        if let Some(item) = t.component_item_for_import(name) {
                            record(&mut result.inputs, name, item.ty);
                        }
                    }
                }
                Payload::ComponentExportSection(s) if depth == 0 => {
                    for row in s {
                        let name = row?.name.name;
                        if let Some(item) = t.component_item_for_export(name) {
                            record(&mut result.outputs, name, item.ty);
                        }
                    }
                }
                _ => {}
            }
        }
        if result.inputs.iter().any(|k| !grants.contains(k)) {
            let mut copy = scheduled(bytes)?;
            result.names = super::names::Names::adapt(&mut copy)?;
            result.execution = Some(copy);
        }
        Ok(result)
    }
}
