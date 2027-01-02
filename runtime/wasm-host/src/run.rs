//! Invoked by the packaged CLI. This process never inherits WASI capabilities into a guest.
use std::{fs::File, io::Read, process::ExitCode};
use teyra_wasm_host::invocation::{MAX_COMPONENT_BYTES, invoke};

fn run() -> Result<(), String> {
    let mut args = std::env::args_os().skip(1);
    let (Some(path), Some(expr), None) = (args.next(), args.next(), args.next()) else {
        return Err("usage: teyra-wasm-run <component.wasm> 'name(args)'".to_string());
    };
    let expr = expr.to_str().ok_or("expected a UTF-8 WAVE expression")?;
    let mut bytes = Vec::new();
    File::open(path)
        .and_then(|input| {
            input
                .take(MAX_COMPONENT_BYTES as u64 + 1)
                .read_to_end(&mut bytes)
        })
        .map_err(|e| format!("reading component: {e}"))?;
    for value in invoke(&bytes, expr).map_err(|e| format!("{e:#}"))? {
        println!("{value}");
    }
    Ok(())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(reason) => {
            eprintln!("{reason}");
            ExitCode::FAILURE
        }
    }
}
