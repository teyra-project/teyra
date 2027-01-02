//! Lift the resource's own representation only in its defining component.
//! Imported borrows are temporary table entries, including when nested in a
//! value. Always release those entries before returning to the caller.
use super::*;
use wit_parser::abi::FlatTypes;

impl Guest<'_> {
    fn resource_op(
        &mut self,
        resource: TypeId,
        interface: Option<&WorldKey>,
        intrinsic: ResourceIntrinsic,
        name: &str,
        reply: &str,
    ) -> Result<()> {
        let (module, field) = self.r.wasm_import_name(
            ABI,
            WasmImport::ResourceIntrinsic {
                interface,
                resource,
                intrinsic,
            },
        );
        self.imported(name, &module, &field)?;
        let decl = format!(
            "import native fn _{name}(n: u32): {reply} from \"wasm/teyra.wit\" as \"{name}\";\n"
        );
        self.g.reserve(decl.len())?;
        self.foreign.push_str(&decl);
        Ok(())
    }
    pub(super) fn resource(
        &mut self,
        id: TypeId,
        key: Option<&WorldKey>,
        export: bool,
    ) -> Result<()> {
        ensure!(
            self.resources.insert(id),
            "ambiguous WIT resource ownership"
        );
        let ty = &self.ty(Type::Id(id)).clone();
        let name = &ty.text;
        let borrowed = self.g.guest_borrows[&ty.stem].text.clone();
        let drop = if export {
            ResourceIntrinsic::ExportedDrop
        } else {
            ResourceIntrinsic::ImportedDrop
        };
        self.resource_op(id, key, drop, &format!("drop{name}"), "void")?;
        self.block(&format!(
            r#"fn _get{borrowed}(p: u32): {borrowed} => new {borrowed} {{ handle: _load32(p) }};
fn _put{borrowed}(p: u32, value: &{borrowed}) {{ _store32(p, value.handle); }}

export fn {name}.release(self: &move Self): void => unsafe _drop{name}(_take{name}(self));

"#
        ))?;
        if export {
            let interface =
                key.ok_or_else(|| format_err!("an exported resource requires an interface"))?;
            self.resource_op(
                id,
                key,
                ResourceIntrinsic::ExportedNew,
                &format!("new{name}"),
                "u32",
            )?;
            self.resource_op(
                id,
                key,
                ResourceIntrinsic::ExportedRep,
                &format!("rep{name}"),
                "u32",
            )?;
            let dtor = self.r.wasm_export_name(
                ABI,
                WasmExport::ResourceDtor {
                    interface,
                    resource: id,
                },
            );
            let serial = self.serial;
            self.serial += 1;
            let destructor = self.g.methods[1].take(format!("destroy{name}"));
            self.exported(&format!("teyraDtor{serial}"), &dtor)?;
            self.handlers
                .push(format!("{destructor} as _destroy{serial}"));
            writeln!(
                self.signatures,
                "// export fn {destructor}(representation: u32): void"
            )?;
            self.block(&format!(r#"export fn {name}.fromRepresentation(value: u32): {name} =>
    new {name} {{ handle: unsafe _new{name}(value) }};

export fn {name}.representation(self: &Self): u32 => unsafe _rep{name}(_peek{name}(self));
export fn {borrowed}.representation(self: &Self): u32 => self.handle;

export fn {name}.borrow(self: &Self): {borrowed} => new {borrowed} {{ handle: self.representation() }};

export native fn teyraDtor{serial}(value: u32): void => _destroy{serial}(value);

"#))?;
        } else {
            self.block(&format!(r#"export fn {name}.borrow(self: &Self): {borrowed} => new {borrowed} {{ handle: _peek{name}(self) }};

fn _end{borrowed}(p: u32) {{ unsafe _drop{name}(_load32(p)); }}

"#))?;
        }
        Ok(())
    }

    fn borrowed_here(&self, t: Type) -> bool {
        let mut storage = [WasmType::I32; 1];
        let mut flat = FlatTypes::new(&mut storage);
        self.r.push_flat(self.world, &t, &mut flat) && flat.to_vec() == [WasmType::I32]
    }
    fn children(&self, t: Type) -> Vec<Type> {
        let Type::Id(id) = t else { return vec![] };
        match &self.r.types[id].kind {
            Kind::Type(ty) | Kind::FixedLengthList(ty, _) | Kind::List(ty) | Kind::Option(ty) => {
                vec![*ty]
            }
            Kind::Map(k, v) => vec![*k, *v],
            Kind::Result(d) => d.ok.into_iter().chain(d.err).collect(),
            Kind::Variant(d) => d.cases.iter().filter_map(|c| c.ty).collect(),
            Kind::Record(d) => d.fields.iter().map(|f| f.ty).collect(),
            Kind::Tuple(d) => d.types.clone(),
            _ => vec![],
        }
    }
    // Follow only the owned data being lifted now. A stream's payload
    // belongs to a later transfer, not the import that returned the reader.
    pub(super) fn track_reply(&mut self, t: Type) {
        if !self.ty(t).own || !self.replies.insert(t) {
            return;
        }
        if let Type::Id(id) = t
            && let Kind::Handle(Handle::Own(owner)) = self.r.types[id].kind
        {
            self.track_reply(Type::Id(owner));
        }
        for child in self.children(t) {
            self.track_reply(child);
        }
    }
    pub(super) fn borrows(&mut self, t: Type) -> bool {
        if let Some(b) = self.borrowed.get(&t) {
            return *b;
        }
        let direct = matches!(t,Type::Id(id) if matches!(self.r.types[id].kind, Kind::Handle(Handle::Borrow(_))))
            && self.borrowed_here(t);
        let found = direct
            || self
                .children(t)
                .into_iter()
                .any(|child| self.borrows(child));
        self.borrowed.insert(t, found);
        found
    }
    fn dynamic_memory(&mut self, ty: Type) -> bool {
        if let Some(found) = self.dynamic.get(&ty) {
            return *found;
        }
        let mut found = ty == Type::String
            || matches!(ty, Type::Id(id) if matches!(self.r.types[id].kind, Kind::List(_) | Kind::Map(..)));
        for child in self.children(ty) {
            found |= self.dynamic_memory(child);
        }
        self.dynamic.insert(ty, found);
        found
    }

    pub(super) fn keep_payload(&mut self, ty: Option<Type>, address: &str) -> String {
        if let Some(ty) = ty
            && self.dynamic_memory(ty)
        {
            format!(
                "(edge: u32): bool => _keeps{}({address}, edge)",
                self.ty(ty).stem
            )
        } else {
            "_guestNoRefs".into()
        }
    }

    // An older suspended result can be filled by cabi_realloc during a
    // younger call. Follow only canonical offsets in the active case. An
    // unfilled slot is zeroed by _allocate, so it keeps no dynamic bytes.
    pub(super) fn walk_pointers(&mut self, t: Type) -> Result<()> {
        if !self.dynamic.get(&t).copied().unwrap_or(false) {
            return Ok(());
        }
        let stem = &self.ty(t).stem;
        let mut code = format!("fn _keeps{stem}(p: u32, edge: u32): bool {{\n");
        if t == Type::String {
            let width = if self.encoding == StringEncoding::UTF8 {
                1
            } else {
                2
            };
            writeln!(
                code,
                "    return _guestCrosses(_load32(p), _load32(p + 4), u32({width}), edge);\n}}\n"
            )?;
            return self.block(&code);
        }
        let Type::Id(id) = t else { unreachable!() };
        let children = self.children(t);
        let kind = &self.r.types[id].kind;
        let tracks = |ty| self.dynamic.get(&ty).copied().unwrap_or(false);
        match kind {
            Kind::Tuple(_) | Kind::Record(_) => {
                for (offset, field) in self.sizes.field_offsets(&children) {
                    if tracks(*field) {
                        writeln!(
                            code,
                            "    if _keeps{}(p + {}, edge) {{ return true; }}",
                            self.ty(*field).stem,
                            offset.size_wasm32()
                        )?;
                    }
                }
            }
            Kind::List(_) | Kind::Map(..) | Kind::FixedLengthList(..) => {
                let size = self.sizes.record(&children).size.size_wasm32();
                if let Kind::FixedLengthList(_, n) = kind {
                    writeln!(code, "    const base = p;\n    const count = u32({n});")?;
                } else {
                    writeln!(
                        code,
                        "    const base = _load32(p);\n    const count = _load32(p + 4);\n    if _guestCrosses(base, count, u32({size}), edge) {{ return true; }}"
                    )?;
                }
                if children.iter().copied().any(tracks) {
                    writeln!(code, "    for (let i = u32(0); i < count; i += 1) {{")?;
                    for (offset, field) in self.sizes.field_offsets(&children) {
                        if tracks(*field) {
                            writeln!(
                                code,
                                "        if _keeps{}(base + i * {size} + {}, edge) {{ return true; }}",
                                self.ty(*field).stem,
                                offset.size_wasm32()
                            )?;
                        }
                    }
                    code.push_str("    }\n");
                }
            }
            _ => {
                let (tag, cases) = match kind {
                    Kind::Option(ty) => (Int::U8, vec![None, Some(*ty)]),
                    Kind::Result(d) => (Int::U8, vec![d.ok, d.err]),
                    Kind::Variant(d) => (d.tag(), d.cases.iter().map(|c| c.ty).collect()),
                    _ => bail!("unsupported WIT pointer container"),
                };
                let offset = self
                    .sizes
                    .payload_offset(tag, cases.iter().map(Option::as_ref))
                    .size_wasm32();
                for (i, item) in cases.into_iter().enumerate() {
                    if let Some(ty) = item
                        && tracks(ty)
                    {
                        writeln!(
                            code,
                            "    if _load{}(p) == {i} {{ return _keeps{}(p + {offset}, edge); }}",
                            flat::bits(tag),
                            self.ty(ty).stem
                        )?;
                    }
                }
            }
        }
        code.push_str("    return false;\n}\n\n");
        self.block(&code)
    }
    fn needs_cleanup(&mut self, t: Type, owned: bool) -> bool {
        if owned {
            self.ty(t).own
        } else {
            self.borrows(t)
        }
    }
    // The same layout walker ends temporary borrows after a call and
    // releases owned arguments if a queued import never accepts them.
    pub(super) fn walk_handles(&mut self, t: Type, owned: bool) -> Result<()> {
        if !self.needs_cleanup(t, owned) {
            return Ok(());
        }
        let prefix = if owned { "_discard" } else { "_end" };
        let stem = &self.ty(t).stem;
        if owned
            && (t == Type::ErrorContext
                || matches!(t, Type::Id(id) if matches!(self.r.types[id].kind, Kind::Resource | Kind::Stream(_) | Kind::Future(_))))
        {
            return self.block(&format!("fn {prefix}{stem}(p: u32) {{\n    const value = _get{stem}(p);\n    value.release();\n}}\n\n"));
        }
        let Type::Id(id) = t else { unreachable!() };
        let mut code = format!("fn {prefix}{stem}(p: u32) {{\n");
        let children = self.children(t);
        let kind = &self.r.types[id].kind;
        match kind {
            Kind::Tuple(_) | Kind::Record(_) => {
                for (offset, field) in self.sizes.field_offsets(&children) {
                    if self.needs_cleanup(*field, owned) {
                        writeln!(
                            code,
                            "    {prefix}{}(p + {});",
                            self.ty(*field).stem,
                            offset.size_wasm32()
                        )?;
                    }
                }
            }
            Kind::List(_) | Kind::Map(..) | Kind::FixedLengthList(..) => {
                let size = self.sizes.record(&children).size.size_wasm32();
                if let Kind::FixedLengthList(_, n) = kind {
                    writeln!(code, "    const base = p;\n    const n = {n};")?;
                } else {
                    code.push_str(
                        "    const base = _load32(p);\n    const n = int(_load32(p + 4));\n",
                    );
                }
                writeln!(code, "    for (let i = 0; i < n; i += 1) {{")?;
                for (offset, field) in self.sizes.field_offsets(&children) {
                    if self.needs_cleanup(*field, owned) {
                        writeln!(
                            code,
                            "        {prefix}{}(base + u32(i) * {size} + {});",
                            self.ty(*field).stem,
                            offset.size_wasm32()
                        )?;
                    }
                }
                code.push_str("    }\n");
            }
            _ => {
                let (tag, cases) = match kind {
                    Kind::Option(ty) => (Int::U8, vec![None, Some(*ty)]),
                    Kind::Result(d) => (Int::U8, vec![d.ok, d.err]),
                    Kind::Variant(d) => (d.tag(), d.cases.iter().map(|c| c.ty).collect()),
                    _ => bail!("unsupported WIT handle container"),
                };
                let offset = self
                    .sizes
                    .payload_offset(tag, cases.iter().map(Option::as_ref))
                    .size_wasm32();
                for (i, item) in cases.into_iter().enumerate() {
                    if let Some(ty) = item
                        && self.needs_cleanup(ty, owned)
                    {
                        writeln!(
                            code,
                            "    if _load{}(p) == {i} {{ {prefix}{}(p + {offset}); }}",
                            flat::bits(tag),
                            self.ty(ty).stem
                        )?;
                    }
                }
            }
        }
        code.push_str("}\n\n");
        self.block(&code)
    }
}

impl Guest<'_> {
    pub(super) fn error_context(&mut self) -> Result<()> {
        let utf8 = self.encoding == StringEncoding::UTF8;
        for (name, raw, args, ret) in [
            (
                "createContext",
                if utf8 {
                    "[error-context-new-utf8]"
                } else {
                    "[error-context-new-utf16]"
                },
                "p: u32, size: u32",
                "u32",
            ),
            (
                "debugContext",
                if utf8 {
                    "[error-context-debug-message-utf8]"
                } else {
                    "[error-context-debug-message-utf16]"
                },
                "handle: u32, p: u32",
                "void",
            ),
            ("dropContext", "[error-context-drop]", "handle: u32", "void"),
        ] {
            self.imported(name, "$root", raw)?;
            writeln!(
                self.foreign,
                "import native fn _{name}({args}): {ret} from \"wasm/teyra.wit\" as \"{name}\";"
            )?;
        }
        self.block(
            r#"export fn WitErrorContext.make(message: &string): WitErrorContext {
    const saved = _mark();
    const p = _allocate(8);
    _putString(p, message);
    const handle = unsafe _createContext(_load32(p), _load32(p + 4));
    _rewind(saved);
    return new WitErrorContext { handle: handle };
}

export fn WitErrorContext.debugMessage(self: &Self): string {
    const saved = _mark();
    const p = _allocate(8);
    unsafe _debugContext(_peekWitErrorContext(self), p);
    const text = _getString(p);
    _rewind(saved);
    return text;
}

export fn WitErrorContext.release(self: &move Self): void => unsafe _dropContext(_takeWitErrorContext(self));

"#,
        )
    }
}
