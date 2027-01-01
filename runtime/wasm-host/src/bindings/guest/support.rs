use super::*;

pub(super) const TASK_IMPORTS: &str = r#"import {
    Future as _GuestFuture, Poll as _GuestPoll, runReady as _guestRunReady
} from "std/tasks";
import { clone as _guestClone } from "std/memory";
import { Context as _GuestContext } from "std/context";
import native fn _taskCancel(): void from "wasm/teyra.wit" as "taskCancel";
import native fn _guestBlock(): void from "wasm/teyra.wit" as "guestBlock";
import native fn _guestUnblock(): void from "wasm/teyra.wit" as "guestUnblock";
import native fn _guestTaskMark(): u64 from "wasm/teyra.cabi" as "taskMark";
import native fn _guestTaskFinish(mark: u64): void from "wasm/teyra.cabi" as "taskFinish";
"#;

// The WIT callback resumes the same Future and the same cleanup closure,
// without retaining a Wasm stack. A parked queue without an external wake
// source is a deadlock, never a reason to spin.
pub(super) const TASKS: &str = r#"enum _GuestOutcome<T> { Ready(T), Cancelled, Stalled }

// WAIT and YIELD return control to the host. Backpressure keeps other
// entries from overwriting the arena, but allows the callback itself.
struct _GuestResume { step: fn(u32, u32, u32): u32; }
fn _guestSaved(): _GuestContext<_GuestResume> => _GuestContext<_GuestResume>.typed();
fn _guestCancelled(): void => unsafe _taskCancel();
fn _guestSave(step: fn(u32, u32, u32): u32) {
    if !_guestSaved().initDefault(new _GuestResume { step: step }, () => {}) { _invalid(); }
    unsafe _guestBlock();
}
fn _guestResume(kind: u32, handle: u32, payload: u32): u32 {
    const saved = _guestSaved().require();
    if !_guestSaved().clearDefault() { _invalid(); }
    unsafe _guestUnblock();
    return saved.step(kind, handle, payload);
}

fn _guestWait<T>(pending: _GuestFuture<T>, mark: u64, area: u32,
    finish: fn(u32, _GuestOutcome<T>): u32): u32 {
    let budget = 32;
    while true {
        match pending.poll() {
            _GuestPoll.Ready(value) => {
                _guestExit(mark);
                return finish(area, _GuestOutcome.Ready(value));
            },
            _GuestPoll.Cancelled => { break; },
            _GuestPoll.Pending => {}
        }
        match _guestRunReady(1) {
            Ok(count) => {
                // A yielding sibling must not starve a ready external event.
                budget -= 1;
                if count == 0 || budget == 0 {
                    budget = 32;
                    const code = _guestSuspend(count == 0);
                    if code != 0 {
                        _guestSave((kind: u32, handle: u32, payload: u32): u32 => {
                            if kind == 6 {
                                pending.cancel();
                                _guestExit(mark);
                                return finish(area, _GuestOutcome.Cancelled);
                            }
                            _guestSignal(kind, handle, payload);
                            return _guestWait(_guestClone(pending), mark, area, _guestClone(finish));
                        });
                        return code;
                    }
                    if count == 0 { break; }
                }
            },
            Err(_) => { break; }
        }
    }
    pending.cancel();
    _guestExit(mark);
    return finish(area, _GuestOutcome.Stalled);
}

"#;

/// Keep raw imports local to the generated file. The compiler supplies
/// range-checked LLVM definitions for this namespace, not host imports.
pub(super) fn helpers(track_allocations: bool) -> String {
    let mut source = String::from(
        r#"import native fn _markRaw(): u32 from "wasm/teyra.cabi" as "mark";
import native fn _rewindRaw(value: u32): void from "wasm/teyra.cabi" as "rewind";
import native fn _allocateRaw(bytes: u32): u32 from "wasm/teyra.cabi" as "allocate";
import native fn _resizeRaw(old: u32, oldSize: u32, alignment: u32, size: u32): u32 from "wasm/teyra.cabi" as "resize";
import native fn _trapRaw(): void from "wasm/teyra.cabi" as "trap";
"#,
    );
    let mut helpers = String::from(if track_allocations {
        r#"
export native fn cabi_realloc(old: u32, oldSize: u32, alignment: u32, size: u32): u32 {
    const result = unsafe _resizeRaw(old, oldSize, alignment, size);
    _guestHostAllocation();
    return result;
}

fn _mark(): u32 => unsafe _markRaw();
fn _rewind(offset: u32) {
    if _guestMayRewind(offset) { unsafe _rewindRaw(offset); }
}
"#
    } else {
        r#"
export native fn cabi_realloc(old: u32, oldSize: u32, alignment: u32, size: u32): u32 =>
    unsafe _resizeRaw(old, oldSize, alignment, size);

fn _mark(): u32 => unsafe _markRaw();
fn _rewind(offset: u32): void => unsafe _rewindRaw(offset);
"#
    });
    helpers.push_str(
        r#"fn _allocate(size: u32): u32 => unsafe _allocateRaw(size);
fn _invalid(): void => unsafe _trapRaw();

"#,
    );
    for (op, suffix, ty) in [
        ("8", "8", "u32"),
        ("16", "16", "u32"),
        ("32", "32", "u32"),
        ("64", "64", "u64"),
        ("8", "I8", "i32"),
        ("16", "I16", "i32"),
        ("32", "I32", "i32"),
        ("64", "I64", "i64"),
        ("F32", "F32", "f32"),
        ("F64", "F64", "f64"),
    ] {
        let signed = if matches!(suffix, "I8" | "I16") {
            "s"
        } else {
            ""
        };
        writeln!(source,"import native fn _read{suffix}(at: u32): {ty} from \"wasm/teyra.cabi\" as \"load{op}{signed}\";").unwrap();
        writeln!(source,"import native fn _write{suffix}(at: u32, n: {ty}): void from \"wasm/teyra.cabi\" as \"store{op}\";").unwrap();
        writeln!(
            helpers,
            "fn _load{suffix}(at: u32): {ty} => unsafe _read{suffix}(at);"
        )
        .unwrap();
        writeln!(
            helpers,
            "fn _store{suffix}(at: u32, n: {ty}): void => unsafe _write{suffix}(at, n);"
        )
        .unwrap();
    }
    source.push_str(&helpers);
    source.push_str("\n");
    source
}

pub(super) const TEXT: &str = r#"fn _code(text: &string, i: int): u32 {
    return match codeUnitAt(text, i) {
        Ok(unit) => u32(unit),
        Err(_) => { _invalid(); return u32(0); }
    };
}

"#;

pub(super) const STRING: &str = r#"fn _getString(p: u32): string {
    const addr = _load32(p);
    const count = _load32(p + 4);
    if count > 65536 { _invalid(); }
    let units: u16[] = [];
    for (let i = 0; i < int(count); i += 1) {
        units.push(u16(_load16(addr + u32(i) * 2)));
    }
    return fromCodeUnits(units);
}

fn _putString(p: u32, value: &string) {
    if value.length > 65536 { _invalid(); }
    const size = u32(value.length);
    const addr = _allocate(size * 2);
    _store32(p, addr);
    _store32(p + 4, size);
    for (let i = 0; i < value.length; i += 1) {
        _store16(addr + u32(i) * 2, _code(value, i));
    }
}

"#;
// Read directly from the checked canonical arena. Copying to an owned
// byte array before decoding would add a full pass over every list item.
pub(super) const STRING_UTF8: &str = r#"fn _getString(p: u32): string {
    const addr = _load32(p);
    const count = _load32(p + 4);
    if count > 131072 { _invalid(); }
    let units: u16[] = [];
    units.reserve(int(count));
    let i = u32(0);
    while i < count {
        const first = _load8(addr + i);
        i += 1;
        if first < 128 {
            units.push(u16(first));
            continue;
        }
        if first < 194 || first > 244 { _invalid(); }
        const tail = first < 224 ? u32(1) : (first < 240 ? u32(2) : u32(3));
        if tail > count - i { _invalid(); }
        const end = i + tail;
        let scalar = first & (tail == 1 ? u32(31) : (tail == 2 ? u32(15) : u32(7)));
        while i < end {
            const next = _load8(addr + i);
            if (next & 192) != 128 { _invalid(); }
            scalar = (scalar << 6) | (next & 63);
            i += 1;
        }
        if (tail == 2 && scalar < 2048) || (tail == 3 && scalar < 65536) ||
            (scalar >= 55296 && scalar <= 57343) || scalar > 1114111 { _invalid(); }
        if scalar <= 65535 {
            units.push(u16(scalar));
        } else {
            const pair = scalar - 65536;
            units.push(u16(pair / 1024 + 55296));
            units.push(u16(pair % 1024 + 56320));
        }
    }
    return fromCodeUnits(units);
}

fn _putString(p: u32, value: &string) {
    if value.length > 131072 { _invalid(); }
    const bytes = match _encodeUtf8(value) {
        Ok(data) => data,
        Err(_) => { _invalid(); return; }
    };
    if bytes.length > 131072 { _invalid(); }
    const size = u32(bytes.length);
    const addr = _allocate(size);
    _store32(p, addr);
    _store32(p + 4, size);
    for (let i = 0; i < bytes.length; i += 1) {
        _store8(addr + u32(i), u32(bytes[i]));
    }
}

"#;
pub(super) const CHAR: &str = r#"fn _getChar(p: u32): string {
    const scalar = _load32(p);
    if scalar > 1114111 || (scalar >= 55296 && scalar <= 57343) { _invalid(); }
    if scalar <= 65535 { return fromCodeUnits([u16(scalar)]); }
    const pair = scalar - 65536;
    return fromCodeUnits([u16(pair / 1024 + 55296), u16(pair % 1024 + 56320)]);
}

fn _putChar(p: u32, value: &string) {
    const first = _code(value, 0);
    if value.length == 1 && (first < 55296 || first > 57343) {
        _store32(p, first);
        return;
    }
    if value.length != 2 || first < 55296 || first > 56319 { _invalid(); }
    const second = _code(value, 1);
    if second < 56320 || second > 57343 { _invalid(); }
    _store32(p, (first - 55296) * 1024 + (second - 56320) + 65536);
}

"#;
