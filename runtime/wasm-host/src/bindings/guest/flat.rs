//! Flatten and unflatten without interpreting the inactive arms of a sum.
//! Slots are zeroed and eight bytes wide. A join such as f32/i64 therefore
//! needs no numeric conversion (which would lose NaN payloads or signed zero).
use super::*;

pub(super) fn lane(ty: WasmType) -> (&'static str, &'static str) {
    match ty {
        WasmType::I32 | WasmType::Length | WasmType::Pointer => ("u32", "32"),
        WasmType::I64 | WasmType::PointerOrI64 => ("u64", "64"),
        WasmType::F32 => ("f32", "F32"),
        WasmType::F64 => ("f64", "F64"),
    }
}

pub(super) fn bits(tag: Int) -> usize {
    match tag {
        Int::U8 => 8,
        Int::U16 => 16,
        Int::U32 => 32,
        Int::U64 => 64,
    }
}

struct Transfer<'a> {
    sizes: &'a SizeAlign,
    r: &'a Resolve,
    lift: bool,
    code: String,
    visits: usize,
}

impl Transfer<'_> {
    fn cell(&mut self, size: usize, offset: usize, index: usize, signed: bool) -> Result<usize> {
        ensure!(
            index < 16 && matches!(size, 8 | 16 | 32 | 64),
            "invalid WIT flat lane"
        );
        let slot = index * 8;
        if self.lift {
            writeln!(
                self.code,
                "    _store{size}(_area + {offset}, _load{size}(_slots + {slot}));"
            )?;
        } else if signed && size < 32 {
            writeln!(
                self.code,
                "    _storeI32(_slots + {slot}, _loadI{size}(_area + {offset}));"
            )?;
        } else {
            writeln!(
                self.code,
                "    _store{size}(_slots + {slot}, _load{size}(_area + {offset}));"
            )?;
        }
        Ok(index + 1)
    }

    fn record<'b>(
        &mut self,
        fields: impl Iterator<Item = &'b Type>,
        offset: usize,
        mut i: usize,
    ) -> Result<usize> {
        for (at, ty) in self.sizes.field_offsets(fields) {
            i = self.value(*ty, offset + at.size_wasm32(), i)?;
        }
        Ok(i)
    }

    fn sum(&mut self, tag: Int, cases: &[Option<Type>], offset: usize, i: usize) -> Result<usize> {
        let b = bits(tag);
        let start = self.cell(b, offset, i, false)?;
        let data = offset
            + self
                .sizes
                .payload_offset(tag, cases.iter().map(Option::as_ref))
                .size_wasm32();
        let mut next = start;
        for (n, item) in cases.iter().enumerate() {
            if let Some(t) = item {
                writeln!(self.code, "    if _load{b}(_area + {offset}) == {n} {{")?;
                next = next.max(self.value(*t, data, start)?);
                self.code.push_str("    }\n");
            }
        }
        Ok(next)
    }

    fn value(&mut self, ty: Type, pos: usize, i: usize) -> Result<usize> {
        self.visits += 1;
        ensure!(
            self.visits <= 8192 && self.code.len() <= MAX_CODE,
            "flat WIT value is too complex"
        );
        let pair = |s: &mut Self| -> Result<usize> {
            s.cell(32, pos, i, false)?;
            s.cell(32, pos + 4, i + 1, false)
        };
        match ty {
            Type::String => pair(self),
            Type::Id(id) => match &self.r.types[id].kind {
                Kind::Type(t) => self.value(*t, pos, i),
                Kind::Handle(_) | Kind::Future(_) | Kind::Stream(_) => self.cell(32, pos, i, false),
                Kind::List(_) | Kind::Map(..) => pair(self),
                Kind::Record(d) => self.record(d.fields.iter().map(|f| &f.ty), pos, i),
                Kind::Tuple(d) => self.record(d.types.iter(), pos, i),
                Kind::FixedLengthList(t, n) => {
                    ensure!(*n <= 8192, "flat fixed-size list exceeds expansion limit");
                    let mut next = i;
                    let stride = self.sizes.size(t).size_wasm32();
                    for item in 0..*n as usize {
                        next = self.value(*t, pos + stride * item, next)?;
                    }
                    Ok(next)
                }
                Kind::Flags(d) => {
                    let size = (self.sizes.size(&ty).size_wasm32() * 8).min(32);
                    let mut next = i;
                    for word in 0..d.repr().count() {
                        next = self.cell(size, pos + 4 * word, next, false)?;
                    }
                    Ok(next)
                }
                Kind::Variant(d) => self.sum(
                    d.tag(),
                    &d.cases.iter().map(|c| c.ty).collect::<Vec<_>>(),
                    pos,
                    i,
                ),
                Kind::Enum(d) => self.cell(bits(d.tag()), pos, i, false),
                Kind::Option(t) => self.sum(Int::U8, &[None, Some(*t)], pos, i),
                Kind::Result(d) => self.sum(Int::U8, &[d.ok, d.err], pos, i),
                _ => bail!("unsupported flat type"),
            },
            _ => self.cell(
                self.sizes.size(&ty).size_wasm32() * 8,
                pos,
                i,
                matches!(ty, Type::S8 | Type::S16),
            ),
        }
    }
}

impl Guest<'_> {
    pub(super) fn transfer(
        &self,
        fields: &[(usize, Type)],
        expected: usize,
        lift: bool,
    ) -> Result<String> {
        let mut transfer = Transfer {
            sizes: &self.sizes,
            r: self.r,
            code: String::new(),
            lift,
            visits: 0,
        };
        let mut index = 0;
        for &(offset, t) in fields {
            index = transfer.value(t, offset, index)?;
        }
        ensure!(
            index == expected,
            "WIT signature and canonical layout disagree"
        );
        Ok(transfer.code)
    }
}
