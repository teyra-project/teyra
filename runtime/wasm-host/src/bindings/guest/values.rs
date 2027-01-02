//! Memory-form canonical ABI values. By design these are asymmetric:
//! guest values own their data and wire values live only in the call arena.
use super::*;

impl Guest<'_> {
    // All owning containers pass the flag down the active path. A normal
    // lift, including a cancelled operation's discard, never registers it.
    fn read_field(&self, t: Type, at: &str) -> String {
        let ty = self.ty(t);
        let watch = if ty.own && !self.replies.is_empty() {
            ", _watch"
        } else {
            ""
        };
        format!("_get{}({at}{watch})", ty.stem)
    }

    fn handle(&mut self, t: Type, name: &str) -> Result<(String, String)> {
        let track = self.replies.contains(&t);
        let lease = if track {
            "    private lease: Shared<int> | null = null;\n"
        } else {
            ""
        };
        self.g.add_type(&format!(
            "export struct {name} {{\n    private handle: u32;\n{lease}}}\n\n"
        ))?;
        if track {
            self.block(&format!(
                r#"fn _dropReply{name}(handle: u32) {{
    const owner = new {name} {{ handle: handle }};
    owner.release();
}}
fn _take{name}(value: &{name}): u32 => _guestReplyHandle(value.handle, value.lease, true);
fn _peek{name}(value: &{name}): u32 => _guestReplyHandle(value.handle, value.lease, false);

"#
            ))?;
        } else {
            self.block(&format!(
                "fn _take{name}(value: &{name}): u32 => value.handle;\nfn _peek{name}(value: &{name}): u32 => value.handle;\n\n"
            ))?;
        }
        let register = if track {
            format!(
                "    if _watch {{ return new {name} {{ handle: h, lease: _guestRemember(h, _dropReply{name}) }}; }}\n"
            )
        } else {
            String::new()
        };
        Ok((
            format!("    const h = _load32(p);\n{register}    return new {name} {{ handle: h }};"),
            format!("    _store32(p, _take{name}(value));"),
        ))
    }

    pub(super) fn values(&mut self, t: Type) -> Result<()> {
        let ty = self.ty(t).clone();
        if t == Type::String {
            return self.block(if self.encoding == StringEncoding::UTF8 {
                support::STRING_UTF8
            } else {
                support::STRING
            });
        }
        if t == Type::Char {
            return self.block(support::CHAR);
        }
        let text = &ty.text;
        let (get, put) = match t {
            Type::Bool => (
                "    return _load8(p) != 0;".into(),
                "    _store8(p, value ? u32(1) : u32(0));".into(),
            ),
            Type::Id(id) => match &self.r.types[id].kind {
                Kind::Record(d) => {
                    let fields = d
                        .fields
                        .iter()
                        .map(|f| (f.name.clone(), f.ty))
                        .collect::<Vec<_>>();
                    self.record(text, &fields)?
                }
                Kind::Tuple(d) => {
                    let fields = d
                        .types
                        .iter()
                        .enumerate()
                        .map(|(i, t)| (format!("item{i}"), *t))
                        .collect::<Vec<_>>();
                    self.record(text, &fields)?
                }
                Kind::Flags(d) => {
                    let mut names = Names::default();
                    let mut reads = vec![];
                    let mut put = String::new();
                    for (i, item) in d.flags.iter().enumerate() {
                        let name = names.take(ident(&item.name, false));
                        let offset = i / 8;
                        let mask = 1u32 << (i % 8);
                        reads.push(format!(
                            "        {name}: (_load8(p + {offset}) & {mask}) != 0"
                        ));
                        writeln!(
                            put,
                            "    if value.{name} {{ _store8(p + {offset}, _load8(p + {offset}) | {mask}); }}"
                        )?;
                    }
                    (
                        format!("    return new {text} {{\n{}\n    }};", reads.join(",\n")),
                        put,
                    )
                }
                Kind::Variant(d) => self.sum(
                    text,
                    d.tag(),
                    d.cases.iter().map(|c| (c.name.as_str(), c.ty)).collect(),
                    false,
                )?,
                Kind::Enum(d) => self.sum(
                    text,
                    d.tag(),
                    d.cases.iter().map(|c| (c.name.as_str(), None)).collect(),
                    false,
                )?,
                Kind::Option(item) => self.sum(
                    text,
                    Int::U8,
                    vec![("none", None), ("some", Some(*item))],
                    false,
                )?,
                Kind::Result(d) => {
                    self.sum(text, Int::U8, vec![("Ok", d.ok), ("Err", d.err)], true)?
                }
                Kind::List(item) => self.list(&ty, *item, None)?,
                Kind::FixedLengthList(item, n) => self.list(&ty, *item, Some(*n))?,
                Kind::Map(key, value) => self.map(&ty, *key, *value)?,
                Kind::Resource | Kind::Stream(_) | Kind::Future(_) => self.handle(t, text)?,
                _ => bail!(
                    "unsupported canonical guest value {}",
                    self.r.types[id].kind.as_str()
                ),
            },
            Type::ErrorContext => self.handle(t, text)?,
            _ => {
                let (suffix, wide) = match t {
                    Type::U8 => ("8", "u32"),
                    Type::U16 => ("16", "u32"),
                    Type::U32 => ("32", "u32"),
                    Type::U64 => ("64", "u64"),
                    Type::S8 => ("I8", "i32"),
                    Type::S16 => ("I16", "i32"),
                    Type::S32 => ("I32", "i32"),
                    Type::S64 => ("I64", "i64"),
                    Type::F32 => ("F32", "f32"),
                    Type::F64 => ("F64", "float"),
                    _ => unreachable!(),
                };
                if wide == text {
                    (
                        format!("    return _load{suffix}(p);"),
                        format!("    _store{suffix}(p, value);"),
                    )
                } else {
                    (
                        format!("    return {text}(_load{suffix}(p));"),
                        format!("    _store{suffix}(p, {wide}(value));"),
                    )
                }
            }
        };
        let name = &ty.stem;
        let watch = if ty.own && !self.replies.is_empty() {
            ", _watch: bool = false"
        } else {
            ""
        };
        self.block(&format!(
            "fn _get{name}(p: u32{watch}): {text} {{\n{get}\n}}\n\nfn _put{name}(p: u32, value: &{text}) {{\n{put}\n}}\n\n"
        ))
    }

    fn record(&self, text: &str, fields: &[(String, Type)]) -> Result<(String, String)> {
        let offsets = self.sizes.field_offsets(fields.iter().map(|(_, ty)| ty));
        let mut names = Names::default();
        let mut get = vec![];
        let mut put = String::new();
        for ((field, _), (offset, ty)) in fields.iter().zip(offsets) {
            let key = names.take(ident(field, false));
            let name = &self.ty(*ty).stem;
            let at = offset.size_wasm32();
            let field = self.read_field(*ty, &format!("p + {at}"));
            get.push(format!("        {key}: {field}"));
            writeln!(put, "    _put{name}(p + {at}, value.{key});")?;
        }
        Ok((
            format!("    return new {text} {{\n{}\n    }};", get.join(",\n")),
            put,
        ))
    }

    fn sum(
        &self,
        text: &str,
        tag: Int,
        cases: Vec<(&str, Option<Type>)>,
        result: bool,
    ) -> Result<(String, String)> {
        ensure!(!cases.is_empty(), "empty WIT sum");
        let mut names = Names::default();
        let width = flat::bits(tag);
        let offset = self
            .sizes
            .payload_offset(tag, cases.iter().map(|(_, ty)| ty.as_ref()))
            .size_wasm32();
        let mut get = format!("    const tag = _load{width}(p);\n");
        let mut put = vec![];
        for (i, (name, ty)) in cases.iter().enumerate() {
            let case = if result {
                (*name).to_owned()
            } else {
                format!("{text}.{}", names.take(ident(name, true)))
            };
            let (value, pattern, write) = if let Some(t) = ty {
                let stem = &self.ty(*t).stem;
                (
                    format!("{case}({})", self.read_field(*t, &format!("p + {offset}"))),
                    format!("{case}(item)"),
                    format!(" _put{stem}(p + {offset}, item);"),
                )
            } else if result {
                (format!("{case}(null)"), format!("{case}(_)"), String::new())
            } else {
                (case.clone(), case.clone(), String::new())
            };
            if i + 1 == cases.len() {
                write!(
                    get,
                    "    if tag != {i} {{ _invalid(); }}\n    return {value};"
                )?;
            } else {
                writeln!(get, "    if tag == {i} {{ return {value}; }}")?;
            }
            put.push(format!(
                "        {pattern} => {{ _store{width}(p, {i});{write} }}"
            ));
        }
        Ok((
            get,
            format!("    match &value {{\n{}\n    }}", put.join(",\n")),
        ))
    }

    fn list(&self, ty: &Ty, item: Type, fixed: Option<u32>) -> Result<(String, String)> {
        let size = self.layout(item)?;
        let stem = &self.ty(item).stem;
        list(
            &ty.text,
            size,
            fixed,
            &self.read_field(item, "at"),
            &format!("_put{stem}(at, value[i]);"),
        )
    }

    fn map(&self, ty: &Ty, key: Type, value: Type) -> Result<(String, String)> {
        let pair = ty.text.strip_suffix("[]").unwrap();
        let fields = [key, value];
        let size = self.sizes.record(&fields).size.size_wasm32();
        let pos = self.sizes.field_offsets(&fields)[1].0.size_wasm32();
        let k = &self.ty(key).stem;
        let v = &self.ty(value).stem;
        list(
            &ty.text,
            size,
            None,
            &format!(
                "new {pair} {{ key: {}, value: {} }}",
                self.read_field(key, "at"),
                self.read_field(value, &format!("at + {pos}"))
            ),
            &format!("_put{k}(at, value[i].key);\n        _put{v}(at + {pos}, value[i].value);"),
        )
    }
}

fn list(
    text: &str,
    size: usize,
    fixed: Option<u32>,
    read: &str,
    write: &str,
) -> Result<(String, String)> {
    let max = MAX_ARENA / size.max(1);
    let (source, target) = if let Some(n) = fixed {
        ensure!(
            n as usize <= max,
            "fixed-length WIT list exceeds the guest arena"
        );
        (
            format!("const base = p;\n    const length = u32({n});"),
            format!("if value.length != {n} {{ _invalid(); }}\n    const base = p;"),
        )
    } else {
        (
            "const base = _load32(p);\n    const length = _load32(p + 4);".to_string(),
            format!(
                "if value.length > {max} {{ _invalid(); }}\n    const base = _allocate(u32(value.length) * {size});\n    _store32(p, base);\n    _store32(p + 4, u32(value.length));"
            ),
        )
    };
    Ok((
        format!(
            r#"    {source}
    if length > {max} {{ _invalid(); }}
    let items: {text} = [];
    for (let i = 0; i < int(length); i += 1) {{
        const at = base + u32(i) * {size};
        items.push({read});
    }}
    return items;"#
        ),
        format!(
            r#"    {target}
    for (let i = 0; i < value.length; i += 1) {{
        const at = base + u32(i) * {size};
        {write}
    }}"#
        ),
    ))
}
