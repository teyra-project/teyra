use super::*;

impl Generator {
    pub(super) fn export(
        &mut self,
        method: &str,
        name: &str,
        interface: &str,
        args: &[(String, Ty)],
        ret: Option<&Ty>,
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
        // A callback cannot own a guest handle or retain a guest borrow. These
        // imports have to be satisfied by another component in the same store.
        if args.iter().any(|(_, t)| t.handle) || ret.is_some_and(|t| t.handle) {
            let note =
                format!("// Link the handle-bearing import {interface}#{name} inside the store.\n");
            self.reserve(note.len())?;
            self.types.push_str(&note);
            return Ok(());
        }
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
