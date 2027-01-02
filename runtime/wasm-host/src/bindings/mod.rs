//! WIT to Teyra. Both the CLI and the in-process host use this pure generator.
//! Never interpolate comments, source text or arbitrary string literals.
mod codecs;
mod functions;
pub mod guest;

use std::collections::{BTreeSet, HashMap, HashSet};
use wasmtime::{Result, bail, ensure};
use wit_parser::{Function, Handle, Resolve, Type, TypeDefKind as Kind, WorldId, WorldItem};

pub(crate) const RESOURCE_DROP: &str = "[resource-drop]";
const MAX_CODE: usize = 4 * 1024 * 1024;
const MAX_FIELDS: usize = 512;

// WIT package names, versions, interface paths, resource method qualifiers,
// and ordinary kebab-case identifiers. Refuse delimiters, escapes, and
// interpolation even when a name came from a decoded binary rather than WIT.
fn checked(s: &str) -> Result<&str> {
    ensure!(
        !s.is_empty()
            && s.len() <= 512
            && s.bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"-_./:+@[]".contains(&c)),
        "unsupported WIT name"
    );
    Ok(s)
}

fn ident(s: &str, pascal: bool) -> String {
    let mut out = String::new();
    let mut cap = pascal;
    for ch in s.chars() {
        if ch.is_ascii_alphanumeric() {
            if out.is_empty() && ch.is_ascii_digit() {
                out.push(if pascal { 'T' } else { 'v' });
            }
            out.push(if cap {
                ch.to_ascii_uppercase()
            } else if out.is_empty() {
                ch.to_ascii_lowercase()
            } else {
                ch
            });
            cap = false;
        } else {
            cap = !out.is_empty() || pascal;
        }
    }
    if out.is_empty() {
        out.push_str("Item");
    }
    if matches!(
        out.as_str(),
        "self"
            | "Self"
            | "return"
            | "defer"
            | "fn"
            | "let"
            | "const"
            | "type"
            | "enum"
            | "struct"
            | "undefined"
            | "Ok"
            | "Err"
            | "null"
            | "void"
            | "bool"
            | "float"
            | "string"
            | "int"
            | "true"
            | "false"
            | "import"
            | "export"
            | "as"
            | "from"
            | "unsafe"
            | "move"
            | "new"
            | "mut"
            | "ref"
            | "in"
            | "for"
            | "while"
            | "loop"
            | "if"
            | "else"
            | "continue"
            | "break"
            | "async"
            | "await"
            | "match"
            | "native"
            | "impl"
            | "test"
            | "macro"
            | "alias"
            | "entity"
            | "take"
            | "style"
            | "animation"
            | "panic"
            | "is"
            | "trait"
            | "i8"
            | "i16"
            | "i32"
            | "i64"
            | "i128"
            | "u8"
            | "u16"
            | "u32"
            | "u64"
            | "u128"
            | "f32"
            | "f64"
            | "clone"
            | "toString"
            | "real"
            | "codeUnitAt"
            | "isFinite"
            | "isNaN"
    ) {
        out.push_str("Value");
    }
    out
}

#[derive(Default)]
struct Names {
    used: HashSet<String>,
    next: HashMap<String, usize>,
}
impl Names {
    fn take(&mut self, name: String) -> String {
        if self.used.insert(name.clone()) {
            return name;
        }
        let n = self.next.entry(name.clone()).or_insert(1);
        loop {
            *n += 1;
            let alt = format!("{name}{n}");
            if self.used.insert(alt.clone()) {
                return alt;
            }
        }
    }
}

#[derive(Clone)]
struct Ty {
    // Signature spelling and a unique stem for the pair of conversion functions.
    text: String,
    stem: String,
    handle: bool,
    own: bool,
    composite: bool,
}
impl Ty {
    fn new(stem: &str) -> Self {
        Self {
            text: stem.into(),
            stem: stem.into(),
            handle: false,
            own: false,
            composite: true,
        }
    }
    fn param(&self) -> String {
        if self.composite && !self.own {
            format!("&{}", self.text)
        } else {
            self.text.clone()
        }
    }
    fn encode(&self, value: &str) -> String {
        format!("_put{}({value})?", self.stem)
    }
    fn decode(&self, value: &str) -> String {
        format!("_get{}({value})?", self.stem)
    }
    fn includes(&mut self, field: &Ty) {
        self.handle |= field.handle;
        self.own |= field.own;
    }
}
#[derive(Default)]
struct Generator {
    guest: bool,
    guest_borrows: HashMap<String, Ty>,
    names: Names,
    methods: [Names; 2],
    seen: HashMap<Type, Ty>,
    uses: BTreeSet<(&'static str, &'static str)>,
    types: String,
    exports: String,
    codecs: String,
    import_fields: String,
    import_calls: String,
    grants: Vec<String>,
    total: usize,
}
impl Generator {
    fn reserve(&mut self, n: usize) -> Result<()> {
        self.total = self.total.saturating_add(n);
        ensure!(self.total <= MAX_CODE, "generated bindings exceed 4 MiB");
        Ok(())
    }

    fn add_type(&mut self, decl: &str) -> Result<()> {
        self.reserve(decl.len())?;
        self.types.push_str(decl);
        Ok(())
    }

    fn codec(&mut self, ty: &Ty, encode: &str, decode: &str) -> Result<()> {
        if self.guest {
            return Ok(());
        }
        let name = &ty.stem;
        let te = &ty.text;
        let body = format!(
            "fn _put{name}(value: &{te}): Result<Json, string> {{\n{encode}\n}}\n\nfn _get{name}(data: &Json): Result<{te}, string> {{\n{decode}\n}}\n\n"
        );
        self.reserve(body.len())?;
        self.codecs.push_str(&body);
        Ok(())
    }

    fn ty(&mut self, r: &Resolve, ty: Type, depth: usize) -> Result<Ty> {
        ensure!(
            depth <= 48 && self.seen.len() <= 4096,
            "WIT type graph exceeds the binding limit"
        );
        if let Some(found) = self.seen.get(&ty) {
            return Ok(found.clone());
        }
        let mapped = if let Type::Id(id) = ty {
            let def = &r.types[id];
            let next = depth + 1;
            match &def.kind {
                Kind::Type(t) => self.ty(r, *t, next)?,
                Kind::Handle(handle) => {
                    let (id, own) = match handle {
                        Handle::Own(i) => (*i, true),
                        Handle::Borrow(i) => (*i, false),
                    };
                    let mut target = self.ty(r, Type::Id(id), next)?;
                    if self.guest && !own {
                        target = self
                            .guest_borrows
                            .get(&target.stem)
                            .ok_or_else(|| wasmtime::format_err!("missing borrowed resource type"))?
                            .clone();
                    }
                    target.own = own;
                    target
                }
                Kind::Unknown => bail!("unresolved WIT type"),
                kind => {
                    let stem = if let Some(name) = def.name.as_deref() {
                        ident(checked(name)?, true)
                    } else {
                        format!("Wit{}", ident(kind.as_str(), true))
                    };
                    let name = self.names.take(stem);
                    self.composite(r, &name, kind, next)?
                }
            }
        } else {
            self.primitive(ty)?
        };
        self.seen.insert(ty, mapped.clone());
        Ok(mapped)
    }

    fn function(
        &mut self,
        r: &Resolve,
        f: &Function,
        interface: &str,
        prefix: &str,
        export: bool,
    ) -> Result<()> {
        let name = checked(&f.name)?;
        ensure!(f.params.len() <= 128, "too many WIT function parameters");
        let method =
            self.methods[usize::from(export)].take(ident(&format!("{prefix}-{name}"), false));
        let mut names = Names::default();
        let mut args = Vec::new();
        for param in &f.params {
            args.push((
                names.take(ident(checked(&param.name)?, false)),
                self.ty(r, param.ty, 0)?,
            ));
        }
        let ret = f.result.map(|t| self.ty(r, t, 0)).transpose()?;
        if export {
            self.export(
                &method,
                name,
                interface,
                &args,
                ret.as_ref(),
                f.kind.is_async(),
            )
        } else {
            self.import(&method, name, interface, &args, ret.as_ref())
        }
    }
}

fn generator() -> Generator {
    let mut g = Generator::default();
    for name in [
        "Bindings",
        "Imports",
        "Json",
        "JsonEntry",
        "Result",
        "Ok",
        "Err",
        "WasmHost",
        "WasmImport",
        "WasmImportCall",
        "WasmModule",
        "WasmTask",
        "WasmImports",
        "WitErrorContext",
        "String",
        "Owned",
        "Self",
        "Bool",
        "I8",
        "I16",
        "I32",
        "I64",
        "U8",
        "U16",
        "U32",
        "U64",
        "F32",
        "F64",
        "Char",
    ] {
        g.names.take(name.into());
    }
    g.methods[1].take("instance".into());
    g.methods[0].take("dispatch".into());
    g.methods[0].take("grants".into());
    g
}

pub fn generate(r: &Resolve, id: WorldId) -> Result<String> {
    let mut g = generator();
    let world = &r.worlds[id];
    for (items, export) in [(&world.exports, true), (&world.imports, false)] {
        for (key, item) in items {
            match item {
                WorldItem::Function(f) => g.function(r, f, "", "", export)?,
                WorldItem::Interface {
                    id, external_id, ..
                } => {
                    let iface = &r.interfaces[*id];
                    let path = external_id.clone().unwrap_or_else(|| r.name_world_key(key));
                    let prefix = iface.name.as_deref().unwrap_or(&path);
                    checked(&path)?;
                    checked(prefix)?;
                    for f in iface.functions.values() {
                        g.function(r, f, &path, prefix, export)?;
                    }
                    for (name, ty) in &iface.types {
                        let value = g.ty(r, Type::Id(*ty), 0)?;
                        if !export && matches!(r.types[*ty].kind, Kind::Resource) {
                            g.host_resource(r, &path, prefix, checked(name)?, &value)?;
                        }
                    }
                }
                WorldItem::Type { id, .. } => {
                    let value = g.ty(r, Type::Id(*id), 0)?;
                    if !export && matches!(r.types[*id].kind, Kind::Resource) {
                        g.host_resource(r, "", "", checked(&r.name_world_key(key))?, &value)?;
                    }
                }
            }
        }
    }
    g.finish()
}

pub(super) fn package(bytes: &[u8]) -> Result<wit_component::DecodedWasm> {
    // The WIT decoder can synthesize an empty world for a core module.
    // A successful empty binding would silently lose the actual core ABI.
    ensure!(
        bytes.starts_with(b"\0asm\x0d\0\x01\0"),
        "expected a component or binary WIT package"
    );
    wit_component::decode(bytes).map_err(|e| wasmtime::format_err!("decode: {e:#}"))
}

pub fn decode(bytes: &[u8], world: Option<&str>) -> Result<(Resolve, WorldId)> {
    use wasmtime::format_err;
    use wit_component::DecodedWasm;
    let decoded = package(bytes)?;
    Ok(match decoded {
        DecodedWasm::Component(r, id) => {
            ensure!(world.is_none(), "a component already specifies its world");
            (r, id)
        }
        DecodedWasm::WitPackage(r, id) => {
            let w = r
                .select_world(&[id], world)
                .map_err(|e| format_err!("{e:#}"))?;
            (r, w)
        }
    })
}
