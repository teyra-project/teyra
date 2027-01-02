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
impl Layout {
    fn owned_args(&self, guest: &Guest<'_>) -> bool {
        self.fields.iter().any(|(_, ty)| guest.ty(*ty).own)
    }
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
        let mut types = vec![];
        for param in &f.params {
            let key = names.take(ident(checked(&param.name)?, false));
            let ty = self.g.ty(self.r, param.ty, 0)?;
            types.push(ty.text.clone());
            params.push(format!(
                "{key}: {}",
                if export { ty.text } else { ty.param() }
            ));
            args.push(key);
        }
        let ret = f.result.map(|t| self.g.ty(self.r, t, 0)).transpose()?;
        let output = ret.as_ref().map(|t| t.text.as_str());
        let typed = format!(
            "export fn {method}({}): {}",
            params.join(", "),
            output.unwrap_or("void")
        );
        self.channels(f, interface, export)?;
        let asynchronous = export && f.kind.is_async();
        let abi = if asynchronous {
            ManglingAndAbi::Legacy(LiftLowerAbi::AsyncCallback)
        } else {
            ABI
        };
        let variant = if export {
            abi.export_variant()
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
                    abi,
                    WasmExport::Func {
                        interface,
                        func: f,
                        kind,
                    },
                )
            };
            let normal = symbol(WasmExportKind::Normal);
            let other = if asynchronous {
                symbol(WasmExportKind::Callback)
            } else {
                symbol(WasmExportKind::PostReturn)
            };
            self.exported(&format!("teyraGuest{i}"), &normal)?;
            self.handlers.push(format!("{method} as _impl{i}"));
            self.g.reserve(typed.len())?;
            writeln!(self.signatures, "// {typed}")?;
            if asynchronous {
                let alternative = typed.replacen("export fn ", "export async fn ", 1);
                self.g.reserve(alternative.len())?;
                writeln!(self.signatures, "// or {alternative}")?;
                self.task_handler(i, &types, output)?;
            }
            self.block(&format!("export native fn teyraGuest{i}{core} {{\n"))?;
            if asynchronous {
                self.exported(&format!("teyraCallback{i}"), &other)?;
                let ret = self.task_return(i, interface, f)?;
                self.handler(i, &layout, f.result, Some(&ret))?;
                self.block(&format!(
                    "}}\n\nexport native fn teyraCallback{i}(event: u32, index: u32, payload: u32): u32 =>\n    _guestResume(event, index, payload);\n\n"
                ))?;
            } else {
                self.exported(&format!("teyraPost{i}"), &other)?;
                self.handler(i, &layout, f.result, None)?;
                let after = signature(&sig.results, None);
                self.block(&format!(
                    "}}\n\nexport native fn teyraPost{i}{after} => _rewind(0);\n\n"
                ))?;
            }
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
            self.block(&self.caller(i, &layout, &args, f.result, None)?)?;
            self.block("}\n\n")?;
            if f.kind.is_async() && self.drives_tasks {
                if let Some(t) = f.result {
                    self.track_reply(t);
                }
                self.wait_helpers()?;
                if self.async_imports.is_empty() {
                    self.imported("subtaskCancel", "$root", "[subtask-cancel]")?;
                    self.imported("subtaskDrop", "$root", "[subtask-drop]")?;
                    self.g.reserve(tasks::SUBTASK_IMPORTS.len())?;
                    self.foreign.push_str(tasks::SUBTASK_IMPORTS);
                }
                let abi = ManglingAndAbi::Legacy(LiftLowerAbi::AsyncCallback);
                let (module, field) = self
                    .r
                    .wasm_import_name(abi, WasmImport::Func { interface, func: f });
                let raw = format!("teyraAsyncHost{i}");
                self.imported(&raw, &module, &field)?;
                let sig = self
                    .r
                    .wasm_signature(self.world, AbiVariant::GuestImportAsync, f);
                let core = signature(&sig.params, sig.results.first().copied());
                let decl = format!(
                    "import native fn _asyncCall{i}{core} from \"wasm/teyra.wit\" as \"{raw}\";\n"
                );
                self.g.reserve(decl.len())?;
                self.foreign.push_str(&decl);
                let lowering = Layout {
                    params: sig.params,
                    indirect: sig.indirect_params,
                    retptr: sig.retptr,
                    result: sig.results.first().copied(),
                    ..layout
                };
                // Async parameters must be owned by the coroutine. The
                // ordinary wrapper keeps its borrowed aggregate signature.
                let parameters = args
                    .iter()
                    .zip(&types)
                    .map(|(name, ty)| format!("{name}: {ty}"))
                    .collect::<Vec<_>>()
                    .join(", ");
                let keeps = self.keep_payload(f.result, "_reply");
                let call = self.caller(i, &lowering, &args, f.result, Some(&keeps))?;
                let owns = lowering.owned_args(self);
                let returns = if owns {
                    format!("_GuestFuture<{}>", output.unwrap_or("null"))
                } else {
                    output.unwrap_or("void").to_owned()
                };
                let body = format!("({parameters}): {returns} {{\n{call}}}\n\n");
                self.g.reserve(body.len())?;
                self.async_imports.push((method, body, owns));
            }
        }
        Ok(())
    }

    // Resolve the implementation through the checked function type. Existing
    // immediate handlers remain valid; an async fn returns Future<T> (or
    // Future<null> for void) and gets its own bounded invocation lifetime.
    fn task_handler(&mut self, id: usize, types: &[String], output: Option<&str>) -> Result<()> {
        let mut params = String::new();
        let mut args = vec![];
        for (i, ty) in types.iter().enumerate() {
            write!(params, ", p{i}: {ty}")?;
            args.push(format!("p{i}"));
        }
        let args = args.join(", ");
        let fields = types.join(", ");
        let result = output.unwrap_or("void");
        let payload = output.unwrap_or("null");
        let ready = if output.is_some() {
            format!("return _finish{id}(area, _GuestOutcome.Ready(handler({args})));")
        } else {
            format!("handler({args});\n    return _finish{id}(area, _GuestOutcome.Ready(null));")
        };
        self.block(&format!(
            r#"fn _invoke{id}(area: u32, handler: fn({fields}): {result}{params}): u32 {{
    {ready}
}}

fn _invoke{id}(area: u32, handler: fn({fields}): _GuestFuture<{payload}>{params}): u32 {{
    const mark = _guestEnter();
    return _guestWait(handler({args}), mark, area, _finish{id});
}}

"#
        ))
    }

    // Canonical task.return takes the result as one lowered *parameter*.
    // This permits more flat lanes than a synchronous function result.
    fn task_return(
        &mut self,
        id: usize,
        interface: Option<&WorldKey>,
        f: &Function,
    ) -> Result<String> {
        let mut reply = f.clone();
        reply.kind = wit_parser::FunctionKind::Freestanding;
        reply.params.clear();
        if let Some(ty) = reply.result.take() {
            reply.params.push(wit_parser::Param {
                name: "value".into(),
                ty,
                span: Default::default(),
            });
        }
        let sig = self
            .r
            .wasm_signature(self.world, AbiVariant::GuestImport, &reply);
        let module = match interface {
            Some(key) => format!("[export]{}", self.r.name_world_key(key)),
            None => "[export]$root".to_string(),
        };
        let raw = format!("taskReturn{id}");
        self.imported(&raw, &module, &format!("[task-return]{}", f.name))?;
        let decl = format!(
            "import native fn _{raw}{} from \"wasm/teyra.wit\" as \"{raw}\";\n",
            signature(&sig.params, None)
        );
        self.g.reserve(decl.len())?;
        self.foreign.push_str(&decl);
        let mut code = String::new();
        let mut args = vec![];
        if let Some(t) = f.result {
            if sig.indirect_params {
                args.push("_reply".to_owned());
            } else if !sig.params.is_empty() {
                writeln!(
                    code,
                    "    const _result = _allocate({});",
                    sig.params.len() * 8
                )?;
                code.push_str(
                    &self
                        .transfer(&[(0, t)], sig.params.len(), false)?
                        .replace("_area", "_reply")
                        .replace("_slots", "_result"),
                );
                for (i, ty) in sig.params.iter().enumerate() {
                    args.push(format!("_load{}(_result + {})", lane(*ty).1, i * 8));
                }
            }
        }
        writeln!(code, "    unsafe _{raw}({});", args.join(", "))?;
        // An immediately completed callback has no outstanding borrows or
        // buffers. All results were lifted before task.return came back.
        code.push_str("    _rewind(0);\n    return u32(0);\n");
        Ok(code)
    }

    fn handler(
        &mut self,
        id: usize,
        layout: &Layout,
        result: Option<Type>,
        task_return: Option<&str>,
    ) -> Result<()> {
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
        let call = if task_return.is_some() {
            // Infer an unannotated handler's return type before resolving
            // overloads. A direct function literal would take contextual
            // types from both candidates, including the Future<null> one.
            writeln!(body, "    const _implementation = _impl{id};")?;
            args.insert(0, "_implementation".into());
            args.insert(
                0,
                if layout.indirect || !layout.fields.is_empty() {
                    "_area"
                } else {
                    "u32(0)"
                }
                .into(),
            );
            format!("_invoke{id}({})", args.join(", "))
        } else {
            format!("_impl{id}({})", args.join(", "))
        };
        let mut finish = String::new();
        for (offset, ty) in &layout.fields {
            if self.borrows(*ty) {
                writeln!(finish, "    _end{}(_area + {offset});", self.ty(*ty).stem)?;
            }
        }
        if task_return.is_some() {
            // The task scope and all borrowed parameters must be released
            // before either terminal canonical operation, exactly once.
            let payload = result.map_or("null", |ty| self.ty(ty).text.as_str());
            writeln!(
                body,
                "    return {call};\n}}\n\nfn _finish{id}(_area: u32, _completion: _GuestOutcome<{payload}>): u32 {{\n{finish}    const _value = match _completion {{"
            )?;
            body.push_str(
                r#"        _GuestOutcome.Ready(value) => value,
        _GuestOutcome.Cancelled => {
            _guestCancelled();
            _rewind(0);
            return u32(0);
        },
        _GuestOutcome.Stalled => panic("WIT guest task cancelled or parked without a wake source")
    };
"#,
            );
        } else if result.is_some() {
            write!(body, "    const _value = {call};\n{finish}")?;
        } else {
            writeln!(body, "    {call};\n{finish}")?;
        }
        if let Some(t) = result {
            let size = self.layout(t)?;
            writeln!(body, "    const _reply = _allocate({size});")?;
            writeln!(body, "    _put{}(_reply, _value);", self.ty(t).stem)?;
            if let Some(ret) = task_return {
                body.push_str(ret);
            } else if layout.retptr {
                writeln!(body, "    return _reply;")?;
            } else if let Some(ty) = layout.result {
                writeln!(body, "    const _result = _allocate(8);")?;
                body.push_str(&self.result_transfer(t, false)?);
                writeln!(body, "    return _load{}(_result);", lane(ty).1)?;
            }
        } else if let Some(ret) = task_return {
            body.push_str(ret);
        }
        self.block(&body)
    }

    fn result_transfer(&self, t: Type, lift: bool) -> Result<String> {
        Ok(self
            .transfer(&[(0, t)], 1, lift)?
            .replace("_area", "_reply")
            .replace("_slots", "_result"))
    }

    // Schedule only the canonical call. The wrapper owns its parameter
    // region even before the coroutine's first poll. Its early cancellation
    // path visits only the active owned fields of the encoded arguments.
    fn prepare_import(
        &self,
        body: &mut String,
        layout: &Layout,
        id: usize,
        result: Option<Type>,
        keeps: &str,
    ) -> Result<()> {
        let mut addresses = vec!["_area"];
        if !layout.indirect {
            addresses.push("_slots");
        }
        if result.is_some() {
            addresses.push("_reply");
        }
        let arguments = addresses.join(", ");
        let parameters = addresses.join(": u32, ");
        let output = result.map_or("void", |ty| self.ty(ty).text.as_str());
        writeln!(
            body,
            "    const _started = _guestShare(false);\n    const _pending = _scheduled{id}(_guestClone(_started), {arguments});\n    return _guestPrepare(_saved, _started, _pending, {keeps}, () => {{ _guestDiscardArgs{id}(_area); }});\n}}\n\nfn _guestDiscardArgs{id}(_area: u32) {{"
        )?;
        for (offset, ty) in &layout.fields {
            if self.ty(*ty).own {
                writeln!(body, "    _discard{}(_area + {offset});", self.ty(*ty).stem)?;
            }
        }
        writeln!(
            body,
            "}}\n\nasync fn _scheduled{id}(_started: Shared<bool>, {parameters}: u32): {output} {{\n    _guestWrite(_started, started => {{ started = true; }});\n    const _scope = _guestLoop().require();"
        )?;
        Ok(())
    }

    fn caller(
        &self,
        id: usize,
        layout: &Layout,
        args: &[String],
        result: Option<Type>,
        result_guard: Option<&str>,
    ) -> Result<String> {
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
        let name = if result_guard.is_some() {
            "_asyncCall"
        } else {
            "_call"
        };
        let call = format!("unsafe {name}{id}({})", values.join(", "));
        if let Some(keeps) = result_guard {
            let prepared = layout.owned_args(self);
            if prepared {
                self.prepare_import(&mut body, layout, id, result, keeps)?;
            } else {
                writeln!(body, "    const _scope = _guestAcquire(_saved, {keeps});")?;
            }
            body.push_str("    defer { _guestRelease(_scope); }\n");
            writeln!(body, "    const _status = {call};")?;
            let owned_result = result
                .filter(|ty| self.ty(*ty).own)
                .map(|ty| self.ty(ty).stem.as_str());
            body.push_str(&tasks::await_subtask(id, prepared, owned_result));
        } else if let Some(ty) = layout.result {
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
            let watch = if result_guard.is_some() && self.ty(t).own {
                ", true"
            } else {
                ""
            };
            writeln!(
                body,
                "    const _value = _get{}(_reply{watch});",
                self.ty(t).stem
            )?;
        }
        if result_guard.is_none() {
            writeln!(body, "    _rewind(_saved);")?;
        }
        if result.is_some() {
            writeln!(body, "    return _value;")?;
        }
        Ok(body)
    }
}
