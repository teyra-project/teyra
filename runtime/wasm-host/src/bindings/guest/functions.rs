use super::flat::lane;
use super::*;

struct Layout {
    fields: Vec<(usize, Type)>,
    size: usize,
    params: Vec<WasmType>,
    indirect: bool,
    retptr: bool,
    result: Option<WasmType>,
}

fn signature(lanes: &[WasmType], result: Option<WasmType>) -> String {
    let params = lanes
        .iter()
        .enumerate()
        .map(|(i, ty)| format!("a{i}: {}", lane(*ty).0))
        .collect::<Vec<_>>();
    format!(
        "({}): {}",
        params.join(", "),
        result.map_or("void", |t| lane(t).0)
    )
}

impl Guest<'_> {
    pub(super) fn function(
        &mut self,
        f: &Function,
        interface: Option<&WorldKey>,
        prefix: &str,
        export: bool,
    ) -> Result<()> {
        let name = checked(&f.name)?;
        ensure!(f.params.len() <= 128, "too many WIT function parameters");
        let method =
            self.g.methods[usize::from(export)].take(ident(&format!("{prefix}-{name}"), false));
        let mut names = Names::default();
        let mut args = vec![];
        let mut params = vec![];
        for param in &f.params {
            let key = names.take(ident(checked(&param.name)?, false));
            let ty = self.g.ty(self.r, param.ty, 0)?;
            params.push(format!(
                "{key}: {}",
                if export { ty.text } else { ty.param() }
            ));
            args.push(key);
        }
        let ret = f.result.map(|t| self.g.ty(self.r, t, 0)).transpose()?;
        let typed = format!(
            "export fn {method}({}): {}",
            params.join(", "),
            ret.as_ref().map_or("void", |t| t.text.as_str())
        );
        self.channels(f, interface, export)?;
        let variant = if export {
            AbiVariant::GuestExport
        } else {
            AbiVariant::GuestImport
        };
        let sig = self.r.wasm_signature(self.world, variant, f);
        let core = signature(&sig.params, sig.results.first().copied());
        let size = self
            .sizes
            .params(f.params.iter().map(|p| &p.ty))
            .size
            .size_wasm32();
        ensure!(size <= MAX_ARENA, "WIT parameters exceed the guest arena");
        let fields = self
            .sizes
            .field_offsets(f.params.iter().map(|p| &p.ty))
            .into_iter()
            .map(|(offset, t)| (offset.size_wasm32(), *t))
            .collect();
        let layout = Layout {
            size,
            fields,
            params: sig.params,
            indirect: sig.indirect_params,
            retptr: sig.retptr,
            result: sig.results.first().copied(),
        };
        let i = self.serial;
        self.serial += 1;
        if export {
            let symbol = |kind| {
                self.r.wasm_export_name(
                    ABI,
                    WasmExport::Func {
                        interface,
                        func: f,
                        kind,
                    },
                )
            };
            let normal = symbol(WasmExportKind::Normal);
            let post = symbol(WasmExportKind::PostReturn);
            self.exported(&format!("teyraGuest{i}"), &normal)?;
            self.exported(&format!("teyraPost{i}"), &post)?;
            self.handlers.push(format!("{method} as _impl{i}"));
            self.g.reserve(typed.len())?;
            writeln!(self.signatures, "// {typed}")?;
            self.block(&format!("export native fn teyraGuest{i}{core} {{\n"))?;
            self.handler(i, &layout, f.result)?;
            let after = signature(&sig.results, None);
            self.block(&format!(
                "}}\n\nexport native fn teyraPost{i}{after} => _rewind(0);\n\n"
            ))?;
        } else {
            let (module, field) = self
                .r
                .wasm_import_name(ABI, WasmImport::Func { interface, func: f });
            let raw = format!("teyraHost{i}");
            self.imported(&raw, &module, &field)?;
            let decl =
                format!("import native fn _call{i}{core} from \"wasm/teyra.wit\" as \"{raw}\";\n");
            self.g.reserve(decl.len())?;
            self.foreign.push_str(&decl);
            self.block(&format!("{typed} {{\n"))?;
            self.caller(i, &layout, &args, f.result)?;
            self.block("}\n\n")?;
        }
        Ok(())
    }

    fn handler(&mut self, id: usize, layout: &Layout, result: Option<Type>) -> Result<()> {
        let mut body = String::new();
        if layout.indirect {
            writeln!(body, "    const _area = a0;")?;
        } else if !layout.fields.is_empty() {
            writeln!(body, "    const _area = _allocate({});", layout.size)?;
            writeln!(
                body,
                "    const _slots = _allocate({});",
                layout.params.len() * 8
            )?;
            for (i, t) in layout.params.iter().enumerate() {
                writeln!(body, "    _store{}(_slots + {}, a{i});", lane(*t).1, i * 8)?;
            }
            body.push_str(&self.transfer(&layout.fields, layout.params.len(), true)?);
        }
        let mut args = vec![];
        for (i, (offset, t)) in layout.fields.iter().enumerate() {
            writeln!(
                body,
                "    const _arg{i} = _get{}(_area + {offset});",
                self.ty(*t).stem
            )?;
            args.push(format!("_arg{i}"));
        }
        let call = format!("_impl{id}({})", args.join(", "));
        let mut finish = String::new();
        for (offset, ty) in &layout.fields {
            if self.borrows(*ty) {
                writeln!(finish, "    _end{}(_area + {offset});", self.ty(*ty).stem)?;
            }
        }
        if let Some(t) = result {
            let size = self.layout(t)?;
            writeln!(
                body,
                "    const _value = {call};\n{finish}    const _reply = _allocate({size});"
            )?;
            writeln!(body, "    _put{}(_reply, _value);", self.ty(t).stem)?;
            if layout.retptr {
                writeln!(body, "    return _reply;")?;
            } else if let Some(ty) = layout.result {
                writeln!(body, "    const _result = _allocate(8);")?;
                body.push_str(&self.result_transfer(t, false)?);
                writeln!(body, "    return _load{}(_result);", lane(ty).1)?;
            }
        } else {
            writeln!(body, "    {call};\n{finish}")?;
        }
        self.block(&body)
    }

    fn result_transfer(&self, t: Type, lift: bool) -> Result<String> {
        Ok(self
            .transfer(&[(0, t)], 1, lift)?
            .replace("_area", "_reply")
            .replace("_slots", "_result"))
    }

    fn caller(
        &mut self,
        id: usize,
        layout: &Layout,
        args: &[String],
        result: Option<Type>,
    ) -> Result<()> {
        let mut body = String::from("    const _saved = _mark();\n");
        let mut values = vec![];
        if !layout.fields.is_empty() {
            writeln!(body, "    const _area = _allocate({});", layout.size)?;
            for ((offset, t), name) in layout.fields.iter().zip(args) {
                writeln!(
                    body,
                    "    _put{}(_area + {offset}, {name});",
                    self.ty(*t).stem
                )?;
            }
            if layout.indirect {
                values.push("_area".into());
            } else {
                let slots = layout.params.len() - usize::from(layout.retptr);
                writeln!(body, "    const _slots = _allocate({});", slots * 8)?;
                body.push_str(&self.transfer(&layout.fields, slots, false)?);
                for (i, t) in layout.params[..slots].iter().enumerate() {
                    values.push(format!("_load{}(_slots + {})", lane(*t).1, i * 8));
                }
            }
        }
        if let Some(t) = result {
            writeln!(body, "    const _reply = _allocate({});", self.layout(t)?)?;
            if layout.retptr {
                values.push("_reply".into());
            }
        }
        let call = format!("unsafe _call{id}({})", values.join(", "));
        if let Some(ty) = layout.result {
            writeln!(
                body,
                "    const _returned = {call};\n    const _result = _allocate(8);"
            )?;
            writeln!(body, "    _store{}(_result, _returned);", lane(ty).1)?;
            body.push_str(
                &self
                    .result_transfer(result.ok_or_else(|| format_err!("missing result"))?, true)?,
            );
        } else {
            writeln!(body, "    {call};")?;
        }
        if let Some(t) = result {
            writeln!(
                body,
                "    const _value = _get{}(_reply);\n    _rewind(_saved);\n    return _value;",
                self.ty(t).stem
            )?;
        } else {
            writeln!(body, "    _rewind(_saved);")?;
        }
        self.block(&body)
    }
}
