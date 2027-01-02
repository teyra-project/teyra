//! One-shot WAVE invocation using the same store and quotas as the SDK.
use super::{Host, Json, Reply, Result, bail, ensure, format_err, json};
use wasm_wave::untyped::UntypedFuncCall;

pub const MAX_COMPONENT_BYTES: usize = 64 << 20;

/// Invoke a standalone component without granting WASI or any host imports.
/// Parsing WAVE before instantiation also rejects trailing input before code runs.
pub fn invoke(bytes: &[u8], expression: &str) -> Result<Vec<String>> {
    ensure!(
        bytes.len() <= MAX_COMPONENT_BYTES && bytes.starts_with(b"\0asm\x0d\0\x01\0"),
        "expected a WebAssembly component of at most 64 MiB"
    );
    ensure!(expression.len() <= 1 << 20, "WAVE invocation is too long");
    let call = UntypedFuncCall::parse(expression).map_err(|e| format_err!("WAVE: {e}"))?;
    let item = call.item_name().map_err(|e| format_err!("WAVE: {e}"))?;
    let mut arguments = Vec::new();
    if let Some(params) = call.params_node() {
        for arg in params.as_tuple().map_err(|e| format_err!("WAVE: {e}"))? {
            arguments.push(&expression[arg.span()]);
        }
    }
    let mut host = Host::new(&json!({"fuel":100_000_000, "memoryBytes":128 << 20}))?;
    host.run(&json!({"op":"load","name":"guest"}), bytes)?;
    let command = json!({
        "op":"wave", "name":"guest",
        "interface":item.instance_name().unwrap_or_default(),
        "export":item.name, "arguments":arguments
    });
    let Reply::Json(Json::Array(values)) = host.run(&command, &[])? else {
        bail!("expected WAVE values")
    };
    values
        .into_iter()
        .map(|value| match value {
            Json::String(text) => Ok(text),
            _ => bail!("expected a WAVE result"),
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wave_keeps_escaped_delimiters_and_resolves_interfaces() {
        let echo = wat::parse_str(include_str!("../tests/echo.wat")).unwrap();
        let arg = r#""a, (\"b\") 🔭""#;
        assert_eq!(invoke(&echo, &format!("echo({arg})")).unwrap(), [arg]);
        assert_eq!(
            invoke(&echo, "numbers.id(18446744073709551615)").unwrap(),
            ["18446744073709551615"]
        );
        assert!(invoke(&echo, "numbers.id(-1)").is_err());
        assert!(invoke(&echo, "numbers.id(2) trailing").is_err());
        assert!(invoke(&echo, "echo()").is_err());
    }

    #[test]
    fn wave_drives_asynchronous_exports_and_grants_no_imports() {
        let binary = wat::parse_str(include_str!("../tests/async.wat")).unwrap();
        assert_eq!(invoke(&binary, "twice(21)").unwrap(), ["42"]);
        let imported = wat::parse_str(
            r#"(component (import "read" (func $read)) (export "run" (func $read)))"#,
        )
        .unwrap();
        assert!(invoke(&imported, "run()").is_err());
        assert!(invoke(b"\0asm\x01\0\0\0", "run()").is_err());
    }
}
