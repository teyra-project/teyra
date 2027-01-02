use super::*;

// Conversions are deliberately fallible on both boundaries. The dynamic
// provider checks the same constraints a second time at the store boundary.
impl Generator {
    pub(super) fn primitive(&mut self, ty: Type) -> Result<Ty> {
        use Type::*;
        if ty == ErrorContext {
            return self.handle("WitErrorContext", "error-context", None);
        }
        let text = match ty {
            Bool => "bool",
            S8 => "i8",
            S16 => "i16",
            S32 => "i32",
            S64 => "i64",
            U8 => "u8",
            U16 => "u16",
            U32 => "u32",
            U64 => "u64",
            F32 => "f32",
            F64 => "float",
            Char | String => "string",
            _ => unreachable!(),
        };
        let stem = match ty {
            F64 => "F64".into(),
            Char => "Char".into(),
            _ => ident(text, true),
        };
        let t = Ty {
            text: text.to_owned(),
            stem,
            handle: false,
            own: false,
            composite: matches!(ty, String | Char),
        };
        match ty {
            Bool => self.codec(
                &t,
                "    return Ok(Json.Boolean(value));",
                r#"    return match data.asBool() {
        Ok(item) => Ok(item),
        Err(_) => Err("expected bool")
    };"#,
            )?,
            Char | String => {
                self.uses.insert(("memory", "clone"));
                // The provider validates a single Unicode scalar at lowering.
                self.codec(
                    &t,
                    "    return Ok(Json.String(clone(value)));",
                    r#"    return match data.asString() {
        Ok(item) => Ok(item),
        Err(_) => Err("expected string")
    };"#,
                )?;
            }
            F32 | F64 => {
                self.uses
                    .extend([("math", "isNaN"), ("math", "isFinite"), ("json", "real")]);
                self.codec(
                    &t,
                    r#"    const n = float(value);
    if isNaN(n) { return Ok(Json.String("nan")); }
    if !isFinite(n) { return Ok(Json.String(n < 0.0 ? "-inf" : "inf")); }
    return real(n);"#,
                    &format!(
                        r#"    match &data {{
        Json.String(s) => {{
            if s == "nan" {{ return Ok({text}(0.0 / 0.0)); }}
            if s == "inf" {{ return Ok({text}(1.0 / 0.0)); }}
            if s == "-inf" {{ return Ok({text}(-1.0 / 0.0)); }}
        }},
        _ => {{}}
    }}
    return match data.asFloat() {{
        Ok(item) => Ok({text}(item)),
        Err(_) => Err("expected {text}")
    }};"#
                    ),
                )?;
            }
            _ => {
                self.uses.insert(("text", "toString"));
                let encode = "    return Ok(Json.Number(toString(value)));";
                if ty == U64 {
                    self.uses.insert(("text", "codeUnitAt"));
                    self.codec(
                        &t,
                        encode,
                        r#"    match &data {
        Json.Number(raw) => {
            const maximum: u64 = 18446744073709551615;
            let n = u64(0);
            if raw.length == 0 { return Err("expected u64"); }
            for (let i = 0; i < raw.length; i += 1) {
                const c = codeUnitAt(raw, i)?;
                if c < 48 || c > 57 { return Err("expected u64"); }
                const digit = u64(c - 48);
                if n > (maximum - digit) / u64(10) { return Err("u64 out of range"); }
                n = n * u64(10) + digit;
            }
            return Ok(n);
        },
        _ => { return Err("expected u64"); }
    }"#,
                    )?;
                } else {
                    let check=match ty {
                        S8=>Some((-128,127i64)), S16=>Some((-32768,32767)), S32=>Some((-2147483648,2147483647)),
                        U8=>Some((0,255)), U16=>Some((0,65535)), U32=>Some((0,4294967295)), S64=>None, _=>unreachable!()
                    }.map(|(lo,hi)|format!("    if n < i64({lo}) || n > i64({hi}) {{ return Err(\"{text} out of range\"); }}\n")).unwrap_or_default();
                    self.codec(
                        &t,
                        encode,
                        &format!(
                            r#"    const n = match data.asI64() {{
        Ok(item) => item,
        Err(_) => {{ return Err("expected {text}"); }}
    }};
{check}    return Ok({text}(n));"#
                        ),
                    )?;
                }
            }
        }
        Ok(t)
    }

    fn handle(&mut self, name: &str, kind: &str, payload: Option<Option<Ty>>) -> Result<Ty> {
        let mut t = Ty::new(name);
        if self.guest {
            // Guest value generation adds the owner after it knows which
            // handles can be returned in the result of an async import.
            t.handle = true;
            t.own = true;
            if kind == "resource" {
                let borrowed = self.names.take(format!("Borrowed{name}"));
                let mut mapped = Ty::new(&borrowed);
                mapped.handle = true;
                self.add_type(&format!(
                    "export struct {borrowed} {{\n    private handle: u32;\n}}\n\n"
                ))?;
                self.guest_borrows.insert(t.stem.clone(), mapped);
            }
            return Ok(t);
        }
        t.handle = true;
        t.own = true;
        self.uses
            .extend([("interop/wasm/runtime", "WasmHost"), ("memory", "clone")]);
        self.add_type(&format!(
            r#"export struct {name} {{
    token: Json;
}}

export fn {name}.release(self: &Self, host: &WasmHost): Result<null, string> =>
    host.release(self.token);

"#
        ))?;
        if let Some(item) = payload {
            let batch = self.names.take(format!("{name}Read"));
            let (text, read) = match item {
                Some(item) => (item.text.clone(), item.decode("raw.values[i]")),
                None => ("bool".to_string(), "true".to_string()),
            };
            self.add_type(&format!(
                r#"export struct {batch} {{
    values: {text}[];
    done: bool;
}}

export fn {name}.poll(self: &Self, host: &WasmHost): Result<{batch}, string> =>
    self.poll(host, 256);

export fn {name}.poll(self: &Self, host: &WasmHost, limit: int): Result<{batch}, string> {{
    const raw = host.poll(self.token, limit)?;
    let values: {text}[] = [];
    for (let i = 0; i < raw.values.length; i += 1) {{
        values.push({read});
    }}
    return Ok(new {batch} {{ values: values, done: raw.done }});
}}

"#
            ))?;
        }
        self.codec(
            &t,
            "    return Ok(clone(value.token));",
            &format!(
                r#"    if data.textOr("kind", "") != "{kind}" || !data.has("$handle") {{
        return Err("expected {kind} handle");
    }}
    return Ok(new {name} {{ token: clone(data) }});"#
            ),
        )?;
        Ok(t)
    }

    pub(super) fn composite(
        &mut self,
        r: &Resolve,
        name: &str,
        kind: &Kind,
        next: usize,
    ) -> Result<Ty> {
        match kind {
            Kind::Record(def) => {
                let mut fields = Vec::new();
                for f in &def.fields {
                    fields.push((checked(&f.name)?.to_owned(), self.ty(r, f.ty, next)?));
                }
                self.record(name, &fields, false)
            }
            Kind::Tuple(def) => {
                let mut fields = Vec::new();
                for (i, ty) in def.types.iter().enumerate() {
                    fields.push((format!("item{i}"), self.ty(r, *ty, next)?));
                }
                self.record(name, &fields, true)
            }
            Kind::Map(key, value) => {
                let fields = [
                    ("key".into(), self.ty(r, *key, next)?),
                    ("value".into(), self.ty(r, *value, next)?),
                ];
                let pair = self.names.take(format!("{name}Entry"));
                let t = self.record(&pair, &fields, true)?;
                self.list(name, t, None)
            }
            Kind::List(item) | Kind::FixedLengthList(item, _) => {
                let t = self.ty(r, *item, next)?;
                let len = if let Kind::FixedLengthList(_, n) = kind {
                    Some(*n)
                } else {
                    None
                };
                self.list(name, t, len)
            }
            Kind::Option(item) => {
                let t = self.ty(r, *item, next)?;
                self.sum(name, &[("none", None), ("some", Some(t))], true, false)
            }
            Kind::Result(res) => {
                let ok = res.ok.map(|t| self.ty(r, t, next)).transpose()?;
                let err = res.err.map(|t| self.ty(r, t, next)).transpose()?;
                self.result(name, ok, err)
            }
            Kind::Variant(def) => {
                let mut cases = Vec::new();
                for c in &def.cases {
                    cases.push((
                        checked(&c.name)?,
                        c.ty.map(|t| self.ty(r, t, next)).transpose()?,
                    ));
                }
                self.sum(name, &cases, false, false)
            }
            Kind::Enum(def) => {
                let mut cases = Vec::new();
                for c in &def.cases {
                    cases.push((checked(&c.name)?, None));
                }
                self.sum(name, &cases, false, true)
            }
            Kind::Flags(def) => {
                let flags = def
                    .flags
                    .iter()
                    .map(|f| checked(&f.name))
                    .collect::<Result<Vec<_>>>()?;
                self.flags(name, &flags)
            }
            Kind::Future(payload) | Kind::Stream(payload) => {
                let kind = if matches!(kind, Kind::Future(_)) {
                    "future"
                } else {
                    "stream"
                };
                let t = payload.map(|t| self.ty(r, t, next)).transpose()?;
                self.handle(name, kind, Some(t))
            }
            Kind::Resource => self.handle(name, "resource", None),
            _ => unreachable!(),
        }
    }

    fn list(&mut self, name: &str, item: Ty, len: Option<u32>) -> Result<Ty> {
        let mut t = Ty::new(name);
        t.text = format!("{}[]", item.text);
        t.includes(&item);
        let check = |v: &str| {
            len.map(|n| {
                format!("    if {v}.length != {n} {{ return Err(\"expected {n} items\"); }}\n")
            })
            .unwrap_or_default()
        };
        let put = item.encode("value[i]");
        let get = item.decode("items[i]");
        self.codec(
            &t,
            &format!(
                r#"{}    let items: Json[] = [];
    items.reserve(value.length);
    for (let i = 0; i < value.length; i += 1) {{
        items.push({put});
    }}
    return Ok(Json.Array(items));"#,
                check("value")
            ),
            &format!(
                r#"    const items = match data.asArray() {{
        Ok(array) => array,
        Err(_) => {{ return Err("expected a list"); }}
    }};
{}    let result: {} = [];
    result.reserve(items.length);
    for (let i = 0; i < items.length; i += 1) {{
        result.push({get});
    }}
    return Ok(result);"#,
                check("items"),
                t.text
            ),
        )?;
        Ok(t)
    }

    fn record(&mut self, name: &str, fields: &[(String, Ty)], tuple: bool) -> Result<Ty> {
        ensure!(fields.len() <= MAX_FIELDS, "record has too many fields");
        let mut ty = Ty::new(name);
        let mut names = Names::default();
        let mut decl = format!("export struct {name} {{\n");
        let mut encode = Vec::new();
        let mut decode = Vec::new();
        let mut keys = Vec::new();
        for (i, (key, t)) in fields.iter().enumerate() {
            ty.includes(t);
            let field = names.take(ident(key, false));
            decl.push_str(&format!("    {field}: {};\n", t.text));
            let put = t.encode(&format!("value.{field}"));
            let raw = if tuple {
                encode.push(put);
                format!("items[{i}]")
            } else {
                self.uses.insert(("json", "JsonEntry"));
                keys.push(format!("\"{key}\""));
                encode.push(format!("new JsonEntry {{ key: \"{key}\", value: {put} }}"));
                format!("data.fieldOrNull(\"{key}\")")
            };
            decode.push(format!("{field}: {}", t.decode(&raw)));
        }
        decl.push_str("}\n\n");
        self.add_type(&decl)?;
        let count = fields.len();
        let (constructor, check) = if tuple {
            (
                "Array",
                format!(
                    r#"    const items = match data.asArray() {{
        Ok(array) => array,
        Err(_) => {{ return Err("expected {name} tuple"); }}
    }};
    if items.length != {count} {{ return Err("invalid {name} tuple length"); }}"#
                ),
            )
        } else {
            (
                "Object",
                format!(
                    r#"    match data.checkRecordKeys([{}]) {{
        Ok(_) => {{}},
        Err(_) => {{ return Err("invalid {name} fields"); }}
    }}
    match &data {{
        Json.Object(fields) => {{
            if fields.length != {count} {{ return Err("missing {name} fields"); }}
        }},
        _ => {{ return Err("expected {name}"); }}
    }}"#,
                    keys.join(", ")
                ),
            )
        };
        self.codec(
            &ty,
            &format!(
                "    return Ok(Json.{constructor}([\n        {}\n    ]));",
                encode.join(",\n        ")
            ),
            &format!(
                "{check}\n    return Ok(new {name} {{\n        {}\n    }});",
                decode.join(",\n        ")
            ),
        )?;
        Ok(ty)
    }

    fn result(&mut self, name: &str, ok: Option<Ty>, err: Option<Ty>) -> Result<Ty> {
        let mut t = Ty::new(name);
        let tag = |val: &Option<Ty>| {
            val.as_ref()
                .map_or_else(|| "null".to_owned(), |v| v.text.clone())
        };
        t.text = format!("Result<{}, {}>", tag(&ok), tag(&err));
        ensure!(
            t.text.len() <= 2048,
            "expanded WIT type exceeds 2048 characters"
        );
        let mut encode = Vec::new();
        let mut decode = String::from(
            r#"    const fields = match data.asObject() {
        Ok(items) => items,
        Err(_) => { return Err("expected result"); }
    };
    if fields.length != 1 { return Err("expected one result case"); }
"#,
        );
        self.uses.insert(("json", "JsonEntry"));
        for (label, key, item) in [("Ok", "ok", ok), ("Err", "err", err)] {
            let (bind, put, get) = if let Some(i) = item {
                t.includes(&i);
                ("item", i.encode("item"), i.decode("fields[0].value"))
            } else {
                ("_", "Json.Null".into(), "null".into())
            };
            encode.push(format!(r#"{label}({bind}) => Ok(Json.Object([new JsonEntry {{ key: "{key}", value: {put} }}]))"#));
            decode.push_str(&format!(
                "    if fields[0].key == \"{key}\" {{ return Ok({label}({get})); }}\n"
            ));
        }
        decode.push_str("    return Err(\"unknown result case\");");
        self.codec(
            &t,
            &format!(
                "    return match &value {{\n        {}\n    }};",
                encode.join(",\n        ")
            ),
            &decode,
        )?;
        Ok(t)
    }

    fn sum(
        &mut self,
        name: &str,
        cases: &[(&str, Option<Ty>)],
        option: bool,
        plain: bool,
    ) -> Result<Ty> {
        ensure!(
            !cases.is_empty() && cases.len() <= MAX_FIELDS,
            "variant must have 1..512 cases"
        );
        let mut ty = Ty::new(name);
        let mut names = Names::default();
        let mut decl = Vec::new();
        let mut encode = Vec::new();
        let mut decode = String::new();
        if plain {
            decode.push_str(&format!(
                r#"    const tag = match data.asString() {{
        Ok(item) => item,
        Err(_) => {{ return Err("expected {name}"); }}
    }};
"#
            ));
        } else {
            self.uses.insert(("json", "JsonEntry"));
            if option {
                decode.push_str(&format!(
                    "    match &data {{ Json.Null => {{ return Ok({name}.None); }}, _ => {{}} }}\n"
                ));
            }
            decode.push_str(&format!(
                r#"    const fields = match data.asObject() {{
        Ok(items) => items,
        Err(_) => {{ return Err("expected {name}"); }}
    }};
    if fields.length != 1 {{ return Err("expected one {name} case"); }}
    const tag = &fields[0].key;
"#
            ));
        }
        for (key, t) in cases {
            let case = names.take(ident(key, true));
            let mut label = format!("{name}.{case}");
            let mut from = label.clone();
            let put = if let Some(t) = t {
                ty.includes(t);
                decl.push(format!("{case}({})", t.text));
                label.push_str("(item)");
                from.push_str(&format!("({})", t.decode("fields[0].value")));
                t.encode("item")
            } else {
                decl.push(case.clone());
                "Json.Null".into()
            };
            if option && *key == "none" {
                encode.push(format!("{label} => Ok(Json.Null)"));
                continue;
            }
            let json = if plain {
                format!("Json.String(\"{key}\")")
            } else {
                format!("Json.Object([new JsonEntry {{ key: \"{key}\", value: {put} }}])")
            };
            encode.push(format!("{label} => Ok({json})"));
            decode.push_str(&format!(
                "    if tag == \"{key}\" {{ return Ok({from}); }}\n"
            ));
        }
        decode.push_str(&format!("    return Err(\"unknown {name} case\");"));
        self.add_type(&format!(
            "export enum {name} {{\n    {}\n}}\n\n",
            decl.join(",\n    ")
        ))?;
        self.codec(
            &ty,
            &format!(
                "    return match &value {{\n        {}\n    }};",
                encode.join(",\n        ")
            ),
            &decode,
        )?;
        Ok(ty)
    }

    fn flags(&mut self, name: &str, items: &[&str]) -> Result<Ty> {
        ensure!(items.len() <= MAX_FIELDS, "too many flags");
        let ty = Ty::new(name);
        let mut names = Names::default();
        let mut decl = format!("export struct {name} {{\n");
        let mut encode = String::from("    let items: Json[] = [];\n");
        let mut decode = format!(
            r#"    const items = match data.asArray() {{
        Ok(array) => array,
        Err(_) => {{ return Err("expected {name} flags"); }}
    }};
    let flags = new {name} {{}};
    for (let i = 0; i < items.length; i += 1) {{
        const tag = match items[i].asString() {{
            Ok(item) => item,
            Err(_) => {{ return Err("expected a flag name"); }}
        }};
"#
        );
        for key in items {
            let field = names.take(ident(key, false));
            let initial = if self.guest { "" } else { " = false" };
            decl.push_str(&format!("    {field}: bool{initial};\n"));
            encode.push_str(&format!(
                "    if value.{field} {{ items.push(Json.String(\"{key}\")); }}\n"
            ));
            decode.push_str(&format!("        if tag == \"{key}\" && !flags.{field} {{ flags.{field} = true; continue; }}\n"));
        }
        decl.push_str("}\n\n");
        encode.push_str("    return Ok(Json.Array(items));");
        decode.push_str(
            "        return Err(\"unknown or duplicate flag\");\n    }\n    return Ok(flags);",
        );
        self.add_type(&decl)?;
        self.codec(&ty, &encode, &decode)?;
        Ok(ty)
    }
}
