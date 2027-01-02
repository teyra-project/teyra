//! A constructor may not have the async type flag. Name it privately while
//! preparing the scheduling copy and restore its public name at both edges.
//! Visit only component names. Core exports, user data, custom sections and
//! strings inside component code are not candidates for replacement.
use std::borrow::Cow;
use wasmparser::{
    ComponentAlias, ComponentInstance, ComponentType, ComponentTypeDeclaration as C,
    InstanceTypeDeclaration as I, Parser, Payload,
};
use wasmtime::{Result, ensure};

const CONSTRUCTOR: &str = "[constructor]";

#[derive(Default)]
pub(crate) struct Names(Option<String>);

impl Names {
    pub fn public<'a>(&self, name: &'a str) -> Cow<'a, str> {
        if let Some(prefix) = &self.0
            && let Some(ty) = name.strip_prefix(prefix)
        {
            return Cow::Owned(format!("{CONSTRUCTOR}{ty}"));
        }
        Cow::Borrowed(name)
    }
    pub fn internal<'a>(&self, name: &'a str) -> Option<Cow<'a, str>> {
        if let Some(prefix) = &self.0 {
            if name.starts_with(prefix) {
                return None;
            }
            if let Some(ty) = name.strip_prefix(CONSTRUCTOR) {
                return Some(Cow::Owned(format!("{prefix}{ty}")));
            }
        }
        Some(Cow::Borrowed(name))
    }

    pub fn adapt(bytes: &mut [u8]) -> Result<Self> {
        if !bytes
            .windows(CONSTRUCTOR.len())
            .any(|b| b == CONSTRUCTOR.as_bytes())
        {
            return Ok(Self::default());
        }
        let mut positions = Vec::new();
        let mut taken = std::collections::HashSet::new();
        let mut visit = |name: &str| {
            if name.starts_with(CONSTRUCTOR) {
                // The parser borrows each verified UTF-8 name from this buffer.
                positions.push(name.as_ptr().addr().wrapping_sub(bytes.as_ptr().addr()));
            } else if let Some(id) = name
                .strip_prefix("teyra")
                .and_then(|n| n.get(..7))
                .and_then(|n| n.parse::<usize>().ok())
            {
                taken.insert(id);
            }
        };
        for p in Parser::new(0).parse_all(bytes) {
            match p? {
                Payload::ComponentImportSection(s) => {
                    for i in s {
                        visit(i?.name.name)
                    }
                }
                Payload::ComponentExportSection(s) => {
                    for e in s {
                        visit(e?.name.name)
                    }
                }
                Payload::ComponentAliasSection(s) => {
                    for a in s {
                        if let ComponentAlias::InstanceExport { name, .. } = a? {
                            visit(name);
                        }
                    }
                }
                Payload::ComponentInstanceSection(s) => {
                    for inst in s {
                        match inst? {
                            ComponentInstance::Instantiate { args, .. } => {
                                for arg in args {
                                    visit(arg.name);
                                }
                            }
                            ComponentInstance::FromExports(fields) => {
                                for e in fields {
                                    visit(e.name.name);
                                }
                            }
                        }
                    }
                }
                Payload::ComponentTypeSection(s) => {
                    for ty in s {
                        visit_type(ty?, &mut visit);
                    }
                }
                _ => {}
            }
        }
        if positions.is_empty() {
            return Ok(Self::default());
        }
        let n = (0..=taken.len()).find(|n| !taken.contains(n)).unwrap();
        let prefix = format!("teyra{n:07}-");
        ensure!(
            prefix.len() == CONSTRUCTOR.len(),
            "too many constructor aliases"
        );
        for pos in positions {
            ensure!(
                bytes
                    .get(pos..)
                    .is_some_and(|s| s.starts_with(CONSTRUCTOR.as_bytes())),
                "invalid constructor position"
            );
            bytes[pos..pos + prefix.len()].copy_from_slice(prefix.as_bytes());
        }
        Ok(Self(Some(prefix)))
    }
}

fn visit_type(ty: ComponentType<'_>, visit: &mut impl FnMut(&str)) {
    match ty {
        ComponentType::Instance(fields) => {
            for field in fields {
                match field {
                    I::Type(t) => visit_type(t, visit),
                    I::Export { name, .. } => visit(name.name),
                    I::Alias(ComponentAlias::InstanceExport { name, .. }) => visit(name),
                    _ => {}
                }
            }
        }
        ComponentType::Component(fields) => {
            for field in fields {
                match field {
                    C::Type(t) => visit_type(t, visit),
                    C::Export { name, .. } => visit(name.name),
                    C::Import(i) => visit(i.name.name),
                    C::Alias(ComponentAlias::InstanceExport { name, .. }) => visit(name),
                    _ => {}
                }
            }
        }
        _ => {}
    }
}
