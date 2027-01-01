//! Pure in-memory WIT handling. Dependency source is passed by the owner,
// never located by following paths contained in a guest-supplied package.
use crate::{Reply, limits::MAX_TRANSFER};
use serde_json::{Value, json};
use wasmtime::{Result, ensure, format_err};
use wit_component::{ComponentEncoder, StringEncoding, embed_component_metadata, targets};
use wit_parser::Resolve;

pub(super) fn process(op: &str, request: &Value, bytes: &[u8]) -> Result<Reply> {
    let mut package = Resolve::default();
    let deps = request
        .get("dependencies")
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .unwrap_or_default();
    ensure!(deps.len() <= 256, "too many WIT dependency packages");
    for (index, input) in deps.iter().enumerate() {
        let input = input
            .as_str()
            .ok_or_else(|| format_err!("expected WIT dependency text"))?;
        package
            .push_str(format!("dep-{index}.wit"), input)
            .map_err(|e| format_err!("dependency {index}: {e:#}"))?;
    }
    let input = request["source"]
        .as_str()
        .ok_or_else(|| format_err!("expected WIT source"))?;
    let id = package
        .push_str("interface.wit", input)
        .map_err(|e| format_err!("WIT: {e:#}"))?;
    if op == "resolve" {
        return Ok(Reply::Json(json!({
            "package":package.packages[id].name.to_string(), "graph":package
        })));
    }
    let world = request["world"].as_str().filter(|s| !s.is_empty());
    let world = package
        .select_world(&[id], world)
        .map_err(|e| format_err!("{e:#}"))?;
    if op == "bindings" {
        let source = if let Some(guest) = request["guest"].as_str().filter(|s| !s.is_empty()) {
            crate::bindings::guest::generate(&package, world, guest)?.0
        } else {
            crate::bindings::generate(&package, world)?
        };
        return Ok(Reply::Bytes(source.into_bytes()));
    }
    if op == "targets" {
        targets(&package, world, bytes, false)
            .map_err(|e| format_err!("component does not implement the selected world: {e:#}"))?;
        return Ok(Reply::Json(json!(package.packages[id].name.to_string())));
    }
    ensure!(
        bytes.starts_with(b"\0asm\x01\0\0\0"),
        "expected a core module to wrap"
    );
    let (mut core, encoding) =
        if let Some(guest) = request["guest"].as_str().filter(|s| !s.is_empty()) {
            let (source, encoding) = crate::bindings::guest::generate(&package, world, guest)?;
            (guest_core(bytes, &source)?, encoding)
        } else {
            (bytes.to_vec(), StringEncoding::UTF8)
        };
    embed_component_metadata(&mut core, &package, world, encoding, false)
        .map_err(|e| format_err!("{e:#}"))?;
    let result = ComponentEncoder::default()
        .module(&core)
        .map_err(|e| format_err!("{e:#}"))?
        .validate(true)
        .encode()
        .map_err(|e| format_err!("canonical ABI: {e:#}"))?;
    ensure!(
        result.len() <= MAX_TRANSFER,
        "component exceeds transfer limit"
    );
    targets(&package, world, &result, false)
        .map_err(|e| format_err!("wrapped interface: {e:#}"))?;
    Ok(Reply::Bytes(result))
}

// The same manifest drives 'component build --guest' and in-process wrapping.
// In the latter case regenerate it in memory from the trusted contract. Only
// rename functions, preserving sections, signatures, and all index spaces.
fn guest_core(bytes: &[u8], source: &str) -> Result<Vec<u8>> {
    use std::collections::{HashMap, HashSet};
    use wasm_encoder::{EntityType, ExportKind, ExportSection, ImportSection, Module, RawSection};
    use wasmparser::{ExternalKind, Parser, Payload, TypeRef};
    let mut exports = HashMap::new();
    let mut imports = HashMap::new();
    for line in source.lines().skip(1).take_while(|l| *l != "// end") {
        let (key, target) = line
            .split_once('=')
            .ok_or_else(|| format_err!("missing WIT name mapping"))?;
        if let Some(symbol) = key.strip_prefix("// export ") {
            ensure!(
                exports.insert(symbol, target).is_none(),
                "duplicate WIT alias"
            );
        } else {
            let symbol = key
                .strip_prefix("// import ")
                .ok_or_else(|| format_err!("invalid WIT name mapping"))?;
            ensure!(
                imports.insert(symbol, target).is_none(),
                "duplicate WIT import"
            );
        }
    }
    let mut module = Module::new();
    let mut seen = HashSet::new();
    for item in Parser::new(0).parse_all(bytes) {
        let section = item?;
        match section {
            Payload::ImportSection(items) => {
                let mut section = ImportSection::new();
                for item in items.into_imports() {
                    let item = item?;
                    let TypeRef::Func(index) = item.ty else {
                        return Err(format_err!("expected a function-only guest import section"));
                    };
                    let key = format!("{}.{}", item.module, item.name);
                    let (owner, name) = if let Some(target) = imports.get(key.as_str()) {
                        ensure!(seen.insert(key), "duplicate canonical guest import");
                        target.split_once('#').unwrap_or(("$root", target))
                    } else {
                        (item.module, item.name)
                    };
                    section.import(owner, name, EntityType::Function(index));
                }
                module.section(&section);
            }
            Payload::ExportSection(items) => {
                let mut section = ExportSection::new();
                for entry in items {
                    let item = entry?;
                    let name = if let Some(target) = exports.remove(item.name) {
                        ensure!(item.kind == ExternalKind::Func, "expected a guest function");
                        target
                    } else {
                        item.name
                    };
                    let kind = match item.kind {
                        ExternalKind::Func => ExportKind::Func,
                        ExternalKind::Global => ExportKind::Global,
                        ExternalKind::Table => ExportKind::Table,
                        ExternalKind::Memory => ExportKind::Memory,
                        ExternalKind::Tag => ExportKind::Tag,
                        _ => return Err(format_err!("unsupported core export kind")),
                    };
                    section.export(name, kind, item.index);
                }
                module.section(&section);
            }
            _ => {
                if let Some((id, range)) = section.as_section() {
                    module.section(&RawSection {
                        id,
                        data: bytes
                            .get(usize::try_from(range.start)?..usize::try_from(range.end)?)
                            .ok_or_else(|| format_err!("invalid core section extent"))?,
                    });
                }
            }
        }
    }
    ensure!(
        exports.is_empty(),
        "core module does not match the generated guest interface"
    );
    Ok(module.finish())
}
