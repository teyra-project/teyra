//! Canonical-ABI adapter for a Teyra implementation of a WIT world.
//! Layouts and core signatures always come from the same resolved world.
//! The application only sees value types. No Teyra heap pointers cross the ABI.
mod channels;
mod flat;
mod functions;
mod resources;
mod support;
mod tasks;
mod values;

use super::*;
use std::fmt::Write;
use wasmtime::format_err;
use wit_component::StringEncoding;
use wit_parser::{
    Int, LiftLowerAbi, ManglingAndAbi, SizeAlign, WasmExport, WasmExportKind, WasmImport, WorldKey,
    abi::{AbiVariant, WasmType},
};
use wit_parser::{ResourceIntrinsic, TypeId};
const ABI: ManglingAndAbi = ManglingAndAbi::Legacy(LiftLowerAbi::Sync);
const MAX_ARENA: usize = 131072;

struct Guest<'a> {
    r: &'a Resolve,
    world: WorldId,
    sizes: SizeAlign,
    g: Generator,
    manifest: String,
    encoding: StringEncoding,
    foreign: String,
    handlers: Vec<String>,
    drives_tasks: bool,
    waits: bool,
    async_imports: Vec<(String, String, bool)>,
    signatures: String,
    adapters: String,
    serial: usize,
    aliases: usize,
    resources: HashSet<TypeId>,
    channels: HashSet<TypeId>,
    borrowed: HashMap<Type, bool>,
    dynamic: HashMap<Type, bool>,
    replies: HashSet<Type>,
}

impl Guest<'_> {
    fn exported(&mut self, name: &str, target: &str) -> Result<()> {
        self.add_alias(false, name, target)
    }
    fn imported(&mut self, name: &str, module: &str, field: &str) -> Result<()> {
        let target = if module == "$root" {
            checked(field)?.to_owned()
        } else if module == "[export]$root" {
            format!("[export]$root#{}", checked(field)?)
        } else {
            format!("{}#{}", checked(module)?, checked(field)?)
        };
        self.add_alias(true, &format!("teyra.wit.{name}"), &target)
    }
    fn add_alias(&mut self, import: bool, name: &str, target: &str) -> Result<()> {
        ensure!(self.aliases < 4096, "too many WIT guest aliases");
        ensure!(
            target.len() <= 1536
                && target
                    .strip_prefix("[export]$root#")
                    .unwrap_or(target)
                    .split('#')
                    .all(|s| checked(s).is_ok()),
            "unsupported canonical ABI symbol"
        );
        self.aliases += 1;
        let kind = if import { "import" } else { "export" };
        let line = format!("// {kind} {name}={target}\n");
        self.g.reserve(line.len())?;
        self.manifest.push_str(&line);
        Ok(())
    }

    fn ty(&self, t: Type) -> &Ty {
        &self.g.seen[&t]
    }

    fn layout(&self, ty: Type) -> Result<usize> {
        let size = self.sizes.size(&ty).size_wasm32();
        ensure!(size <= MAX_ARENA, "WIT value exceeds the guest arena");
        Ok(size)
    }

    fn block(&mut self, s: &str) -> Result<()> {
        self.g.reserve(s.len())?;
        self.adapters.push_str(s);
        Ok(())
    }
}

pub fn generate(r: &Resolve, world: WorldId, module: &str) -> Result<(String, StringEncoding)> {
    // The module is interpreted relative to the generated source. Only the
    // caller may provide it. WIT names cannot select a local module.
    ensure!(
        module.len() <= 512
            && (module.starts_with("./") || module.starts_with("../"))
            && module.split('/').all(|p| !p.is_empty()
                && p.bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b".-_".contains(&c)))
            && !matches!(module.rsplit('/').next(), Some("." | "..")),
        "--guest expects a relative Teyra module such as ./main"
    );
    let mut sizes = SizeAlign::default();
    sizes
        .fill(r, world)
        .map_err(|e| format_err!("WIT layout: {e:#}"))?;
    let mut g = generator();
    g.guest = true;
    let w = &r.worlds[world];
    let drives_tasks = w.exports.values().any(|item| match item {
        WorldItem::Function(f) => f.kind.is_async(),
        WorldItem::Interface { id, .. } => r.interfaces[*id]
            .functions
            .values()
            .any(|f| f.kind.is_async()),
        _ => false,
    });
    let mut out = Guest {
        r,
        world,
        sizes,
        g,
        manifest: String::new(),
        encoding: StringEncoding::UTF16,
        foreign: String::new(),
        handlers: vec![],
        drives_tasks,
        waits: false,
        async_imports: vec![],
        signatures: String::new(),
        adapters: String::new(),
        serial: 0,
        aliases: 0,
        resources: HashSet::new(),
        channels: HashSet::new(),
        borrowed: HashMap::new(),
        dynamic: HashMap::new(),
        replies: HashSet::new(),
    };
    if out.drives_tasks {
        out.imported("taskCancel", "[export]$root", "[task-cancel]")?;
        out.imported("guestBlock", "$root", "[backpressure-inc]")?;
        out.imported("guestUnblock", "$root", "[backpressure-dec]")?;
    }
    for (items, export) in [(&w.exports, true), (&w.imports, false)] {
        for (key, item) in items {
            match item {
                WorldItem::Function(f) => out.function(f, None, "", export)?,
                WorldItem::Interface { id, .. } => {
                    let iface = &r.interfaces[*id];
                    let path = r.name_world_key(key);
                    let prefix = checked(iface.name.as_deref().unwrap_or(&path))?;
                    for f in iface.functions.values() {
                        out.function(f, Some(key), prefix, export)?;
                    }
                    for ty in iface.types.values() {
                        out.g.ty(r, Type::Id(*ty), 0)?;
                        if matches!(r.types[*ty].kind, Kind::Resource) {
                            out.resource(*ty, Some(key), export)?;
                        }
                    }
                }
                WorldItem::Type { id, .. } => {
                    out.g.ty(r, Type::Id(*id), 0)?;
                    if matches!(r.types[*id].kind, Kind::Resource) {
                        out.resource(*id, None, export)?;
                    }
                }
            }
        }
    }

    // Allocate companion names last, preserving every existing WIT name
    // (including a real import whose name already ends in "-async").
    let subtasks = !out.async_imports.is_empty();
    let prepared = out.async_imports.iter().any(|(_, _, owns)| *owns);
    for (method, body, owns) in std::mem::take(&mut out.async_imports) {
        let name = out.g.methods[0].take(format!("{method}Async"));
        let keyword = if owns { "fn" } else { "async fn" };
        let signature = format!("export {keyword} {name}");
        out.g.reserve(signature.len())?;
        out.adapters.push_str(&signature);
        out.adapters.push_str(&body);
    }
    if out.g.seen.contains_key(&Type::ErrorContext) {
        out.g.ty(r, Type::String, 0)?;
        out.error_context()?;
    }
    let mut wires=out.g.seen.iter().filter(|(t,_)| {
        !matches!(t,Type::Id(id) if matches!(r.types[*id].kind,Kind::Type(_)|Kind::Handle(_)))
    }).map(|(t,v)|(v.stem.clone(),*t)).collect::<Vec<_>>();
    wires.sort_by(|a, b| a.0.cmp(&b.0));
    for (_, t) in wires {
        out.values(t)?;
        out.walk_handles(t, false)?;
        out.walk_pointers(t)?;
        if subtasks || (out.drives_tasks && !out.channels.is_empty()) {
            out.walk_handles(t, true)?;
        }
    }
    let mut source = format!("// @teyra-wit-guest v1 {}\n", out.encoding);
    source.push_str(&out.manifest);
    source.push_str("// end\n// Implement these functions in the selected module. Regenerate this file when the WIT changes.\n");
    source.push_str(&out.signatures);
    source.push('\n');
    if !out.handlers.is_empty() {
        writeln!(
            source,
            "import {{ {} }} from \"{module}\";",
            out.handlers.join(", ")
        )?;
    }
    let code_units = out.g.seen.contains_key(&Type::Char);
    if out.g.seen.contains_key(&Type::String) {
        let helpers = if out.encoding == StringEncoding::UTF8 {
            "readGuestUtf8 as _readGuestUtf8, lowerGuestUtf8 as _lowerGuestUtf8"
        } else {
            "readGuestUtf16 as _readGuestUtf16, writeGuestUtf16 as _writeGuestUtf16"
        };
        writeln!(
            source,
            "import {{ {helpers} }} from \"std/interop/wasm/guest\";"
        )?;
    }
    if code_units {
        source.push_str("import { codeUnitAt, fromCodeUnits } from \"std/text\";\n");
    }
    if out.drives_tasks {
        source.push_str(support::TASK_IMPORTS);
        if out.waits {
            source.push_str(tasks::IMPORTS);
        }
    }
    source.push_str(&out.foreign);
    source.push_str(&support::helpers(out.drives_tasks && out.waits));
    if out.drives_tasks {
        source.push_str(if out.waits {
            tasks::WAITS
        } else {
            tasks::LOCAL
        });
        source.push_str(support::TASKS);
        if prepared {
            source.push_str(tasks::PREPARE);
        }
    }
    if code_units {
        source.push_str(support::TEXT);
    }
    source.push_str(&out.g.types);
    source.push_str(&out.adapters);
    ensure!(source.len() <= MAX_CODE, "generated bindings exceed 4 MiB");
    Ok((source, out.encoding))
}
