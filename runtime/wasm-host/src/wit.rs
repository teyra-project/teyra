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
        let source = crate::bindings::generate(&package, world)?;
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
    let mut core = bytes.to_vec();
    embed_component_metadata(&mut core, &package, world, StringEncoding::UTF8, false)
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
