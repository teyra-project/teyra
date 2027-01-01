//! Optional companion for "teyra component bindings". No compiler or
//! execution engine is needed to inspect a WIT package or a component.
mod bindings;

use std::io::{Read, Write};
use std::path::PathBuf;
use wasmtime::{Result, bail, ensure, format_err};

fn main() -> Result<()> {
    let mut args = std::env::args_os().skip(1);
    let path = PathBuf::from(
        args.next()
            .ok_or_else(|| format_err!("expected a WIT file, package directory or component"))?,
    );
    let mut world = None;
    let mut guest = None;
    let mut output = None;
    while let Some(flag) = args.next() {
        let arg = args
            .next()
            .ok_or_else(|| format_err!("missing flag value"))?;
        if flag == "--world" && world.is_none() {
            world = Some(
                arg.into_string()
                    .map_err(|_| format_err!("the world must be UTF-8"))?,
            );
        } else if flag == "--guest" && guest.is_none() {
            guest = Some(
                arg.into_string()
                    .map_err(|_| format_err!("the module path must be UTF-8"))?,
            );
        } else if flag == "-o" && output.is_none() {
            output = Some(PathBuf::from(arg));
        } else {
            bail!("unsupported or repeated flag");
        }
    }
    let metadata = std::fs::metadata(&path)?;
    let binary = if metadata.is_file() {
        ensure!(metadata.len() <= 64 * 1024 * 1024, "input exceeds 64 MiB");
        let mut f = std::fs::File::open(&path)?;
        let mut magic = [0; 4];
        f.read_exact(&mut magic).is_ok() && &magic == b"\0asm"
    } else {
        ensure!(metadata.is_dir(), "expected a regular file or directory");
        false
    };
    let (r, selected) = if binary {
        let bytes = std::fs::read(path)?;
        bindings::decode(&bytes, world.as_deref())?
    } else {
        let mut r = wit_parser::Resolve::default();
        let (package, _) = r.push_path(&path).map_err(|e| format_err!("WIT: {e:#}"))?;
        let w = r
            .select_world(&[package], world.as_deref())
            .map_err(|e| format_err!("{e:#}"))?;
        (r, w)
    };
    let source = if let Some(module) = guest {
        bindings::guest::generate(&r, selected, &module)?.0
    } else {
        bindings::generate(&r, selected)?
    };
    if let Some(out) = output {
        let mut f = std::fs::File::create_new(out)?;
        f.write_all(source.as_bytes())?;
        f.flush()?;
    } else {
        std::io::stdout().lock().write_all(source.as_bytes())?;
    }
    Ok(())
}
