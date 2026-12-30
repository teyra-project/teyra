//! In-memory wiring only. Never resolve a guest library name as a host path.
use super::{
    Reply, field,
    limits::{MAX_MODULES, MAX_TRANSFER, number},
};
use serde_json::Value as Json;
use std::collections::{HashMap, HashSet};
use wasm_compose::graph::{Component, CompositionGraph, EncodeOptions, ExportIndex};
use wasmparser::{Validator, WasmFeatures};
use wasmtime::{Result, ensure, format_err};

fn label<'a>(query: &'a Json, key: &str) -> Result<&'a str> {
    if query[key].as_str() == Some("") {
        return Ok("");
    }
    field(query, key)
}

struct Part<'a> {
    name: &'a str,
    bytes: &'a [u8],
    dynamic: bool,
}

fn parts<'a>(query: &'a Json, mut bytes: &'a [u8], linking: bool) -> Result<Vec<Part<'a>>> {
    let rows = query["parts"]
        .as_array()
        .ok_or_else(|| format_err!("expected binary parts"))?;
    ensure!(
        (if linking { 1 } else { 2 }..=MAX_MODULES).contains(&rows.len()),
        "wrong number of binary parts"
    );
    let mut names = HashSet::new();
    let mut result = Vec::new();
    for (i, row) in rows.iter().enumerate() {
        let name = label(row, "name")?;
        ensure!(
            name.is_empty() == (!linking && i == 0),
            "missing or unexpected binary name"
        );
        ensure!(
            name.len() <= 512 && !name.contains('\0') && names.insert(name),
            "invalid or duplicate binary name"
        );
        let n = number(row, "size", 0, bytes.len() as u64)? as usize;
        let (data, rest) = bytes.split_at(n);
        bytes = rest;
        let magic = if linking {
            b"\0asm\x01\0\0\0"
        } else {
            b"\0asm\x0d\0\x01\0"
        };
        ensure!(data.starts_with(magic), "wrong binary kind for {name}");
        let dynamic = row["dynamic"].as_bool().unwrap_or(false);
        ensure!(
            !dynamic || linking,
            "dl-openable is only for shared libraries"
        );
        result.push(Part {
            name,
            bytes: data,
            dynamic,
        });
    }
    ensure!(bytes.is_empty(), "unexpected trailing bytes in Wasm inputs");
    Ok(result)
}

fn link(query: &Json, parts: &[Part]) -> Result<Vec<u8>> {
    let stack = number(query, "stack", 1 << 20, 16 << 20)?;
    ensure!(
        stack > 0 && stack % 16 == 0,
        "stack size must be a positive multiple of 16"
    );
    let use_libdl = query["libdl"].as_bool().unwrap_or(false);
    let mut linker = wit_component::Linker::default();
    linker
        .stack_size(stack as u32)
        .use_built_in_libdl(use_libdl);
    linker.encoder().validate(true);
    for part in parts {
        // The built-in implementation is itself inserted as a library with
        // this exact name. Keep the guest namespace unique before encoding.
        ensure!(
            !use_libdl || part.name != "libdl.so",
            "libdl.so is reserved by the built-in libdl"
        );
        ensure!(
            !part.dynamic || use_libdl,
            "dl-openable libraries require libdl"
        );
        linker
            .library(part.name, part.bytes, part.dynamic)
            .map_err(|e| format_err!("invalid shared module {}: {e:#}", part.name))?;
    }
    linker
        .encode()
        .map_err(|e| format_err!("linking shared modules: {e:#}"))
}

// Every part must contribute to the entry. Check the whole graph before
// encoding, including disconnected cycles and duplicate assignments.
fn check_graph(n: usize, connections: &[(usize, Option<ExportIndex>, usize, usize)]) -> Result<()> {
    let mut used = HashSet::new();
    let mut remaining = vec![0; n];
    let mut deps = vec![Vec::new(); n];
    for &(source, _, target, import) in connections {
        ensure!(
            source != 0 && used.insert((target, import)),
            "invalid source or duplicate component import"
        );
        remaining[source] += 1;
        deps[target].push(source);
    }
    let mut pending = vec![0];
    let mut visited = 0;
    while let Some(node) = pending.pop() {
        visited += 1;
        for &source in &deps[node] {
            remaining[source] -= 1;
            if remaining[source] == 0 {
                pending.push(source);
            }
        }
    }
    ensure!(visited == n, "unused component or cyclic component graph");
    Ok(())
}

fn compose(query: &Json, parts: &[Part]) -> Result<Vec<u8>> {
    let features = WasmFeatures::default()
        | WasmFeatures::CM_FIXED_LENGTH_LISTS
        | WasmFeatures::CM_ERROR_CONTEXT;
    let mut validator = Validator::new_with_features(features);
    let mut graph = CompositionGraph::new();
    let mut ids = Vec::new();
    let mut instances = Vec::new();
    let mut names = HashMap::new();
    for (i, part) in parts.iter().enumerate() {
        let component = Component::from_bytes(&mut validator, format!("part{i}"), part.bytes)
            .map_err(|e| format_err!("invalid component {}: {e:#}", part.name))?;
        ensure!(
            component.imports().len() <= 4096 && component.exports().len() <= 4096,
            "component interface too large"
        );
        let id = graph
            .add_component(component)
            .map_err(|e| format_err!("{e:#}"))?;
        let instance = graph.instantiate(id).map_err(|e| format_err!("{e:#}"))?;
        names.insert(part.name, i);
        ids.push(id);
        instances.push(instance);
    }
    let mut connections = Vec::new();
    let edges = query["connections"]
        .as_array()
        .ok_or_else(|| format_err!("expected component connections"))?;
    ensure!(edges.len() <= 4096, "too many component connections");
    if edges.is_empty() {
        // Match each entry import to a unique plug. Unmatched names stay as
        // typed imports of the composed component, with no ambient grants.
        for (import, name, _) in graph.get_component(ids[0]).unwrap().imports() {
            let mut found = false;
            for (source, &id) in ids.iter().enumerate().skip(1) {
                if let Some((export, _, _)) = graph.get_component(id).unwrap().export_by_name(name)
                {
                    ensure!(!found, "ambiguous component import {name}");
                    found = true;
                    connections.push((source, Some(export), 0, import.0));
                }
            }
        }
    } else {
        for edge in edges {
            let lookup = |key| -> Result<usize> {
                let name = label(edge, key)?;
                names
                    .get(name)
                    .copied()
                    .ok_or_else(|| format_err!("unknown component {name}"))
            };
            let source = lookup("from")?;
            let target = lookup("to")?;
            let import_name = field(edge, "import")?;
            let export_name = label(edge, "export")?;
            let (import, _) = graph
                .get_component(ids[target])
                .unwrap()
                .import_by_name(import_name)
                .ok_or_else(|| format_err!("unknown component import {import_name}"))?;
            let export = if export_name.is_empty() {
                None // bind a complete instance
            } else {
                Some(
                    graph
                        .get_component(ids[source])
                        .unwrap()
                        .export_by_name(export_name)
                        .ok_or_else(|| format_err!("unknown component export {export_name}"))?
                        .0,
                )
            };
            connections.push((source, export, target, import.0));
        }
    }
    check_graph(parts.len(), &connections)?;
    for (source, export, target, import) in connections {
        graph
            .connect(instances[source], export, instances[target], import)
            .map_err(|e| format_err!("incompatible component connection: {e:#}"))?;
    }
    let bytes = graph
        .encode(EncodeOptions {
            export: Some(instances[0]),
            define_components: true,
            validate: false, // validate below with exactly the same enabled features
        })
        .map_err(|e| format_err!("cannot encode component: {e:#}"))?;
    Validator::new_with_features(features)
        .validate_all(&bytes)
        .map_err(|e| format_err!("invalid composition: {e:#}"))?;
    Ok(bytes)
}

pub(super) fn process(op: &str, query: &Json, bytes: &[u8]) -> Result<Reply> {
    let linking = op == "link";
    let inputs = parts(query, bytes, linking)?;
    let output = if linking {
        link(query, &inputs)?
    } else {
        compose(query, &inputs)?
    };
    ensure!(
        output.len() <= MAX_TRANSFER,
        "composed binary exceeds transfer limit"
    );
    Ok(Reply::Bytes(output))
}

#[test]
fn built_in_libdl_cannot_shadow_an_explicit_guest_library() {
    let parts = [Part {
        name: "libdl.so",
        bytes: b"\0asm\x01\0\0\0",
        dynamic: false,
    }];
    let message = link(&serde_json::json!({ "libdl": true }), &parts)
        .unwrap_err()
        .to_string();
    assert!(message.contains("libdl.so is reserved"), "{message}");
}
