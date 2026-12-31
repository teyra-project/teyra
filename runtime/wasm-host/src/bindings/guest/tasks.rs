//! Per-invocation async lowering shared by WIT channels and async imports.
//! The executor polls runnable coroutines before suspending the Wasm stack.
//! Only canonical handles and offsets cross the guest boundary.

pub(super) const SUBTASK_IMPORTS: &str = r#"import native fn _subtaskCancel(handle: u32): u32 from "wasm/teyra.wit" as "subtaskCancel";
import native fn _subtaskDrop(handle: u32): void from "wasm/teyra.wit" as "subtaskDrop";
"#;

// GuestImportAsync returns a packed status. Only an immediate Returned
// carries no handle. Otherwise the terminal event has to be received (or a
// synchronous cancellation acknowledged) before dropping the handle.
pub(super) const AWAIT_SUBTASK: &str = r#"    if _status != 2 {
        const _subtask = _status >> 4;
        if _subtask == 0 { _invalid(); }
        defer {
            if _guestRemove(_scope, _subtask) != null { unsafe _subtaskCancel(_subtask); }
            unsafe _subtaskDrop(_subtask);
        }
        let _state = _status & 15;
        if _state < 2 { _state = await _guestPark(_scope, _subtask, u32(1)); }
        if _state != 2 {
            const _cancelled = _guestDeferred<null>();
            _cancelled.cancel();
            await _cancelled.future();
            _invalid();
        }
    }
"#;

pub(super) const LOCAL: &str = r#"fn _guestEnter(): u64 => unsafe _guestTaskMark();
fn _guestExit(mark: u64) { unsafe _guestTaskFinish(mark); }
fn _guestWaitExternal(): bool => false;

"#;

pub(super) const IMPORTS: &str = r#"import { Context as _GuestContext } from "std/context";
import { Deferred as _GuestDeferred, deferred as _guestDeferred } from "std/tasks";
import { share as _guestShare, read as _guestRead, write as _guestWrite } from "std/memory";
"#;

pub(super) const WAITS: &str = r#"struct _GuestWaiter {
    handle: u32;
    expected: u32;
    signal: _GuestDeferred<u32>;
}
struct _GuestLoop {
    setId: u32;
    event: u32;
    base: u32;
    active: int;
    waiting: _GuestWaiter[];
}
fn _guestLoop(): _GuestContext<Shared<_GuestLoop>> => _GuestContext<Shared<_GuestLoop>>.typed();

fn _guestEnter(): u64 {
    const mark = unsafe _guestTaskMark();
    const state = _guestShare(new _GuestLoop {
        setId: u32(0), event: _allocate(8), base: u32(0), active: 0, waiting: []
    });
    if !_guestLoop().initDefault(state, () => {}) { _invalid(); }
    return mark;
}

fn _guestExit(mark: u64) {
    // Cancellation runs the active defer blocks, including the synchronous
    // cancellation of every copy still holding a pointer into this arena.
    unsafe _guestTaskFinish(mark);
    const loopState = _guestLoop().require();
    _guestRead(loopState, state => {
        if state.active != 0 || state.waiting.length != 0 { _invalid(); }
        if state.setId != 0 { unsafe _channelDropSet(state.setId); }
    });
    if !_guestLoop().clearDefault() { _invalid(); }
}

// Overlapping operations may finish out of order. Reclaim the common mark
// only when every outstanding canonical transfer has released its storage.
fn _guestAcquire(): Shared<_GuestLoop> {
    const loopState = _guestLoop().require();
    _guestWrite(loopState, state => {
        if state.active == 0 { state.base = _mark(); }
        state.active += 1;
    });
    return loopState;
}

fn _guestRelease(loopState: &Shared<_GuestLoop>) {
    _guestWrite(loopState, state => {
        if state.active <= 0 { _invalid(); }
        state.active -= 1;
        if state.active == 0 { _rewind(state.base); }
    });
}

fn _guestPark(loopState: &Shared<_GuestLoop>, handle: u32, expected: u32): _GuestFuture<u32> {
    const signal = _guestDeferred<u32>();
    _guestWrite(loopState, state => {
        if state.setId == 0 { state.setId = unsafe _channelNewSet(); }
        unsafe _channelJoin(handle, state.setId);
        state.waiting.push(new _GuestWaiter {
            handle: handle, expected: expected, signal: _guestClone(signal)
        });
    });
    return signal.future();
}

fn _guestRemove(loopState: &Shared<_GuestLoop>, handle: u32): _GuestWaiter | null {
    return _guestWrite(loopState, state => {
        for (let i = 0; i < state.waiting.length; i += 1) {
            if state.waiting[i].handle == handle {
                unsafe _channelJoin(handle, u32(0));
                const entry = _guestClone(state.waiting[i]);
                const last = state.waiting.length - 1;
                if i != last { state.waiting[i] = _guestClone(state.waiting[last]); }
                state.waiting.pop();
                return entry;
            }
        }
        return null;
    });
}

fn _guestWaitExternal(): bool {
    const loopState = _guestLoop().require();
    const setId = _guestRead(loopState, state => state.waiting.length == 0 ? u32(0) : state.setId);
    if setId == 0 { return false; }
    const event = _guestRead(loopState, state => state.event);
    const kind = unsafe _channelWait(setId, event);
    if kind == 6 { return false; }
    const handle = _load32(event);
    const payload = _load32(event + 4);
    // The Started notification of a lowered subtask is not its result.
    if kind == 1 && payload == 1 { return true; }
    match _guestRemove(loopState, handle) {
        pending: _GuestWaiter => {
            if kind != pending.expected || !pending.signal.resolve(payload) { _invalid(); }
        },
        null => { _invalid(); }
    }
    return true;
}

"#;
