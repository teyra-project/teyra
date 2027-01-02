use super::*;

impl Generator {
    pub(super) fn export(
        &mut self,
        method: &str,
        name: &str,
        interface: &str,
        args: &[(String, Ty)],
        ret: Option<&Ty>,
        asynchronous: bool,
    ) -> Result<()> {
        self.uses.insert(("interop/wasm/runtime", "WasmModule"));
        let params = args
            .iter()
            .map(|(n, t)| format!(", {n}: {}", t.param()))
            .collect::<String>();
        let items = args
            .iter()
            .map(|(n, t)| t.encode(n))
            .collect::<Vec<_>>()
            .join(", ");
        let te = ret.map_or("null", |ty| &ty.text);
        let result = ret.map_or("Ok(null)".into(), |ty| {
            format!("_get{}(_reply[0])", ty.stem)
        });
        let count = usize::from(ret.is_some());
        let body = format!(
            r#"export fn Bindings.{method}(self: &Self{params}): Result<{te}, string> {{
    const _reply = self.instance.call("{name}", [{items}], "{interface}")?;
    if _reply.length != {count} {{
        return Err("unexpected result count for {name}");
    }}
    return {result};
}}

"#
        );
        self.reserve(body.len())?;
        self.exports.push_str(&body);
        if asynchronous {
            self.uses.insert(("interop/wasm/runtime", "WasmTask"));
            let base = ident(method, true);
            let begin = self.methods[1].take(format!("start{base}"));
            let task = self.names.take(format!("{base}Task"));
            let state = self.names.take(format!("{base}State"));
            let case = ret.map_or("Ready".to_string(), |t| format!("Ready({})", t.text));
            let value = ret.map_or(format!("{state}.Ready"), |t| {
                format!("{state}.Ready({})", t.decode("batch.values[0]"))
            });
            self.add_type(&format!(
                r#"export enum {state} {{
    Pending,
    {case}
}}

export struct {task} {{
    task: WasmTask;
}}

export fn {task}.poll(self: &Self): Result<{state}, string> {{
    const batch = self.task.poll()?;
    if !batch.done {{ return Ok({state}.Pending); }}
    if batch.values.length != {count} {{ return Err("unexpected result count for {name}"); }}
    return Ok({value});
}}

export fn {task}.discard(self: &Self): Result<null, string> => self.task.discard();

"#
            ))?;
            let body = format!(
                r#"export fn Bindings.{begin}(self: &Self{params}): Result<{task}, string> {{
    const _task = self.instance.startCall("{name}", [{items}], "{interface}")?;
    return Ok(new {task} {{ task: _task }});
}}

"#
            );
            self.reserve(body.len())?;
            self.exports.push_str(&body);
        }
        Ok(())
    }

    pub(super) fn host_resource(
        &mut self,
        r: &Resolve,
        interface: &str,
        prefix: &str,
        name: &str,
        ty: &Ty,
    ) -> Result<()> {
        let id = self.ty(r, Type::U32, 0)?;
        let method = self.methods[0].take(ident(&format!("{prefix}-drop-{name}"), false));
        self.import(
            &method,
            &format!("{}{name}", RESOURCE_DROP),
            interface,
            &[("id".into(), id.clone())],
            None,
        )?;
        self.uses.insert(("json", "JsonEntry"));
        let ticket = &ty.text;
        self.add_type(&format!(
            r#"// Only an import callback can mint an application-owned resource.
export fn {ticket}.fromId(id: u32): Result<{ticket}, string> {{
    const token = Json.Object([new JsonEntry {{ key: "$new", value: {} }}]);
    return Ok(new {ticket} {{ token: token }});
}}

export fn {ticket}.hostId(self: &Self): Result<u32, string> {{
    const key = self.token.has("$new") ? "$new" : "id";
    return _get{}(self.token.fieldOrNull(key));
}}

"#,
            id.encode("id"),
            id.stem
        ))?;
        Ok(())
    }

    pub(super) fn import(
        &mut self,
        method: &str,
        name: &str,
        interface: &str,
        args: &[(String, Ty)],
        ret: Option<&Ty>,
    ) -> Result<()> {
        for sym in ["WasmImport", "WasmImportCall", "WasmImports"] {
            self.uses.insert(("interop/wasm/runtime", sym));
        }
        let params = args
            .iter()
            .map(|(n, t)| format!("{n}: {}", t.param()))
            .collect::<Vec<_>>()
            .join(", ");
        let te = ret.map_or("null", |t| &t.text);
        let field = format!("    {method}: fn({params}): Result<{te}, string>;\n");
        let grant =
            format!(r#"        new WasmImport {{ name: "{name}", interfaceName: "{interface}" }}"#);
        let count = args.len();
        let mut call = format!(
            r#"    if call.name == "{name}" && call.interfaceName == "{interface}" {{
        if call.arguments.length != {count} {{
            return Err("unexpected argument count for {name}");
        }}
"#
        );
        let mut actual = Vec::new();
        for (i, (_, t)) in args.iter().enumerate() {
            let data = t.decode(&format!("call.arguments[{i}]"));
            call.push_str(&format!("        const _arg{i} = {data};\n"));
            actual.push(format!("_arg{i}"));
        }
        let invoke = format!("self.{method}({})?", actual.join(", "));
        if let Some(t) = ret {
            call.push_str(&format!(
                "        const _output = {invoke};\n        return Ok([{}]);\n",
                t.encode("_output")
            ));
        } else {
            call.push_str(&format!("        {invoke};\n        return Ok([]);\n"));
        }
        call.push_str("    }\n");
        self.reserve(field.len() + call.len() + grant.len())?;
        self.import_fields.push_str(&field);
        self.import_calls.push_str(&call);
        self.grants.push(grant);
        Ok(())
    }

    pub(super) fn finish(mut self) -> Result<String> {
        if !self.codecs.is_empty() || !self.import_calls.is_empty() {
            self.uses.insert(("json", "Json"));
        }
        let mut code = String::from(
            "// Generated from the selected WIT world. Regenerate with teyra component bindings.\n",
        );
        let mut paths = std::collections::BTreeMap::new();
        for (path, sym) in self.uses {
            paths.entry(path).or_insert_with(Vec::new).push(sym);
        }
        for (path, names) in paths {
            code.push_str(&format!(
                "import {{ {} }} from \"std/{path}\";\n",
                names.join(", ")
            ));
        }
        code.push('\n');
        code.push_str(&self.types);
        if !self.exports.is_empty() {
            code.push_str("export struct Bindings {\n    instance: WasmModule;\n}\n\n");
            code.push_str(&self.exports);
        }
        if !self.import_fields.is_empty() {
            code.push_str(&format!(
                r#"export struct Imports {{
{}}}

export fn Imports.grants(self: &Self): WasmImports {{
    const functions = [
{}
    ];
    return new WasmImports {{ functions: functions }};
}}

export fn Imports.dispatch(self: &Self, call: &WasmImportCall): Result<Json[], string> {{
{}    return Err("undeclared component callback");
}}

"#,
                self.import_fields,
                self.grants.join(",\n"),
                self.import_calls
            ));
        }
        code.push_str(self.codecs.trim_end());
        code.push('\n');
        ensure!(code.len() <= MAX_CODE, "generated bindings exceed 4 MiB");
        Ok(code)
    }
}
