//! Per-invocation async lowering shared by WIT channels and async imports.
//! The executor polls runnable coroutines before yielding a WIT callback.
//! Only canonical handles and offsets cross the guest boundary.

pub(super) const SUBTASK_IMPORTS: &str = r#"import native fn _subtaskCancel(handle: u32): u32 from "wasm/teyra.wit" as "subtaskCancel";
import native fn _subtaskDrop(handle: u32): void from "wasm/teyra.wit" as "subtaskDrop";
"#;

// GuestImportAsync returns a packed status. Only an immediate Returned
// carries no handle. Otherwise the terminal event has to be received (or a
// synchronous cancellation acknowledged) before dropping the handle.
pub(super) fn await_subtask(id: usize, prepared: bool, owned_result: Option<&str>) -> String {
    let cancelled = if prepared {
        format!("if _state == 3 {{ _guestDiscardArgs{id}(_area); }}\n            ")
    } else {
        String::new()
    };
    // Cancellation may race with a Returned result or a StartCancelled
    // notification. Both may already be in the wakeup queue. Reclaim the
    // correct side of the transfer before dropping the subtask and region.
    let waiting = if prepared || owned_result.is_some() {
        let mut cleanup = String::new();
        if prepared {
            cleanup.push_str(&format!(
                "\n                    if _terminal == 3 {{ _guestDiscardArgs{id}(_area); }}"
            ));
        }
        if let Some(stem) = owned_result {
            cleanup.push_str(&format!(
                "\n                    if _terminal == 2 {{ _discard{stem}(_reply); }}"
            ));
        }
        format!(
            r#"const _resumed = _guestShare(false);
            const _wake = _guestPark(_scope, _subtask, u32(1));
            defer {{
                if !_guestRead(_resumed, value => value) {{
                    let _terminal = u32(0);
                    if _guestRemove(_scope, _subtask) != null {{
                        _terminal = unsafe _subtaskCancel(_subtask);
                    }} else {{
                        _terminal = match _wake.poll() {{
                            _GuestPoll.Ready(status) => status,
                            _ => u32(0)
                        }};
                    }}{cleanup}
                }}
            }}
            _state = await _guestClone(_wake);
            _guestWrite(_resumed, value => {{ value = true; }});"#
        )
    } else {
        r#"defer {
                if _guestRemove(_scope, _subtask) != null { unsafe _subtaskCancel(_subtask); }
            }
            _state = await _guestPark(_scope, _subtask, u32(1));"#
            .to_owned()
    };
    format!(
        r#"    if _status != 2 {{
        const _subtask = _status >> 4;
        if _subtask == 0 {{ _invalid(); }}
        defer {{ unsafe _subtaskDrop(_subtask); }}
        let _state = _status & 15;
        if _state < 2 {{
            {waiting}
        }}
        if _state != 2 {{
            {cancelled}const _cancelled = _guestDeferred<null>();
            _cancelled.cancel();
            await _cancelled.future();
            _invalid();
        }}
    }}
"#
    )
}

// Owned arguments are already encoded while the coroutine is queued.
// A pre-poll cancellation runs no coroutine defer, so its task owns the
// prepared region until the first poll transfers that duty to the body.
pub(super) const PREPARE: &str = r#"fn _guestPrepare<T>(base: u32, started: Shared<bool>,
    pending: _GuestFuture<T>, keeps: fn(u32): bool, discard: fn(): void): _GuestFuture<T> {
    match pending.task() {
        task: _GuestTask => {
            if task.pending() {
                const scope = _guestReserve(base, task.id(), keeps);
                task.onFinish(() => {
                    if !_guestRead(started, value => value) {
                        discard();
                        _guestRelease(scope);
                    }
                });
                return _guestOwn(pending);
            }
        },
        null => {}
    }
    discard();
    _rewind(base);
    return pending;
}

"#;

pub(super) const LOCAL: &str = r#"fn _guestEnter(): u64 => unsafe _guestTaskMark();
fn _guestExit(mark: u64) { unsafe _guestTaskFinish(mark); }
fn _guestSuspend(block: bool): u32 => block ? u32(0) : u32(1);
fn _guestSignal(kind: u32, handle: u32, payload: u32) {
    if kind != 0 { _invalid(); }
}

"#;

pub(super) const IMPORTS: &str = r#"import native fn _channelPoll(setId: u32, at: u32): u32 from "wasm/teyra.wit" as "channelPoll";
import {
    Deferred as _GuestDeferred, deferred as _guestDeferred,
    Task as _GuestTask, ownFuture as _guestOwn, currentTaskId as _guestCurrentTaskId
} from "std/tasks";
import {
    share as _guestShare, read as _guestRead, write as _guestWrite,
    downgrade as _guestWeak, upgrade as _guestUpgrade
} from "std/memory";
"#;

pub(super) const WAITS: &str = r#"struct _GuestWaiter {
    handle: u32;
    expected: u32;
    signal: _GuestDeferred<u32>;
}
struct _GuestLoop {
    setId: u32;
    event: u32;
    hostEnd: u32;
    origin: u32;
    regions: _GuestRegion[];
    waiting: _GuestWaiter[];
    owned: _GuestTransfer[];
    replies: _GuestReply[];
}
struct _GuestReply {
    handle: u32;
    owner: Weak<int>;
    drop: fn(u32): void;
}
struct _GuestRegion {
    ticket: u64;
    base: u32;
    keeps: fn(u32): bool;
}
struct _GuestTransfer {
    ticket: u64;
    handle: u32;
    drop: fn(u32, u32): void;
    delivered: bool;
    pinned: bool;
    code: u32;
}
fn _guestLoop(): _GuestContext<Shared<_GuestLoop>> => _GuestContext<Shared<_GuestLoop>>.typed();

fn _guestEnter(): u64 {
    const mark = unsafe _guestTaskMark();
    const event = _allocate(8);
    const origin = event + 8 - _mark();
    const state = _guestShare(new _GuestLoop {
        setId: u32(0), event: event, hostEnd: u32(0), origin: origin,
        regions: [], waiting: [], owned: [], replies: []
    });
    if !_guestLoop().initDefault(state, () => {}) { _invalid(); }
    return mark;
}

fn _guestExit(mark: u64) {
    // Cancellation runs the active defer blocks, including the synchronous
    // cancellation of every copy still holding a pointer into this arena.
    unsafe _guestTaskFinish(mark);
    const loopState = _guestLoop().require();
    // A completed copy may have lost its consumer to a sibling cancellation.
    // Its handle still belongs to this invocation until explicitly taken.
    while true {
        const tail = _guestWrite(loopState, state => state.owned.pop());
        match tail {
            item: _GuestTransfer => { _guestFinishTransfer(item, true); },
            null => { break; }
        }
    }
    // The result being exported, or an owner deliberately kept in a
    // context, is still alive. An abandoned future has no such owner.
    while true {
        const tail = _guestWrite(loopState, state => state.replies.pop());
        match tail {
            item: _GuestReply => {
                match _guestUpgrade(item.owner) {
                    owner: Shared<int> => { _guestWrite(owner, index => { index = -2; }); },
                    null => { item.drop(item.handle); }
                }
            },
            null => { break; }
        }
    }
    _guestRead(loopState, state => {
        if state.regions.length != 0 || state.waiting.length != 0 { _invalid(); }
        if state.setId != 0 { unsafe _channelDropSet(state.setId); }
    });
    if !_guestLoop().clearDefault() { _invalid(); }
}

// Future.poll clones its payload. Each returned handle shares its own
// single-use slot across every copy, independently of the wire arena.
// A nonnegative slot belongs to this invocation, -1 is consumed and
// -2 outlived its invocation. Remove consumed slots in constant time.
fn _guestRemember(handle: u32, drop: fn(u32): void): Shared<int> {
    return _guestWrite(_guestLoop().require(), state => {
        const owner = _guestShare(state.replies.length);
        state.replies.push(new _GuestReply {
            handle: handle, owner: _guestWeak(owner), drop: _guestClone(drop)
        });
        return owner;
    });
}
fn _guestReplyHandle(handle: u32, lease: &(Shared<int> | null), consume: bool): u32 {
    match &lease {
        owner: Shared<int> => {
            const slot = _guestWrite(owner, index => {
                const previous = index;
                if consume { index = -1; }
                return previous;
            });
            if slot == -1 { _invalid(); }
            if consume && slot >= 0 {
                _guestWrite(_guestLoop().require(), state => {
                    const last = state.replies.length - 1;
                    if slot > last || state.replies[slot].handle != handle { _invalid(); }
                    if slot != last {
                        state.replies[slot] = _guestClone(state.replies[last]);
                        match _guestUpgrade(state.replies[slot].owner) {
                            moved: Shared<int> => { _guestWrite(moved, index => { index = slot; }); },
                            null => {}
                        }
                    }
                    state.replies.pop();
                });
            }
        },
        null => {}
    }
    return handle;
}

// A unique task ID prevents stale completions from closing a reused handle,
// even across invocations of this instance.
fn _guestDelivered(code: u32): u64 {
    const ticket = _guestCurrentTaskId() ?? u64(0);
    _guestWrite(_guestLoop().require(), state => {
        for (let i = 0; i < state.owned.length; i += 1) {
            if state.owned[i].ticket == ticket {
                state.owned[i].delivered = true;
                state.owned[i].code = code;
                return;
            }
        }
        _invalid();
    });
    return ticket;
}

// The event may have transferred an owned item even if the coroutine is
// cancelled before it can consume its wakeup. Record the code immediately.
fn _guestCopyEvent(loopState: &Shared<_GuestLoop>, handle: u32, code: u32) {
    _guestWrite(loopState, state => {
        for (let i = 0; i < state.owned.length; i += 1) {
            if state.owned[i].handle == handle {
                state.owned[i].code = code;
                return;
            }
        }
        _invalid();
    });
}

fn _guestFinishTransfer(transfer: &_GuestTransfer, abort: bool): u32 {
    if abort { transfer.drop(transfer.handle, transfer.code); }
    if transfer.pinned { _guestReleaseTicket(_guestLoop().require(), transfer.ticket); }
    return transfer.handle;
}

fn _guestDetach(ticket: u64, abort: bool): _GuestTransfer | null {
    return _guestWrite(_guestLoop().require(), state => {
        for (let i = 0; i < state.owned.length; i += 1) {
            if state.owned[i].ticket == ticket {
                if abort && state.owned[i].delivered { return null; }
                const entry = _guestClone(state.owned[i]);
                const last = state.owned.length - 1;
                if i != last { state.owned[i] = _guestClone(state.owned[last]); }
                state.owned.pop();
                return entry;
            }
        }
        _invalid();
        return null;
    });
}

fn _guestTake(ticket: u64): u32 => match _guestDetach(ticket, false) {
    transfer: _GuestTransfer => _guestFinishTransfer(transfer, false),
    null => panic("expired WIT transfer")
};

fn _guestAbort(ticket: u64) {
    match _guestDetach(ticket, true) {
        transfer: _GuestTransfer => { _guestFinishTransfer(transfer, true); },
        null => {}
    }
}

fn _guestWatch<T>(handle: u32, close: fn(u32, u32): void, pending: _GuestFuture<T>,
    pinned: bool, base: u32, keeps: fn(u32): bool): _GuestFuture<T> {
    match pending.task() {
        task: _GuestTask => {
            if task.pending() {
                // Claim before the first poll, including pre-start cancellation.
                const ticket = task.id();
                if pinned { _guestReserve(base, ticket, keeps); }
                _guestWrite(_guestLoop().require(), state => {
                    state.owned.push(new _GuestTransfer {
                        ticket: ticket, handle: handle, drop: _guestClone(close),
                        delivered: false, pinned: pinned, code: u32(4294967295)
                    });
                });
                task.onFinish(() => { _guestAbort(ticket); });
                return _guestOwn(pending);
            }
        },
        null => {}
    }
    close(handle, u32(4294967295));
    if pinned { _rewind(base); }
    return pending;
}

// A synchronous nested import may wake a suspended sibling whose result
// needs fresh storage. Never rewind past such an allocation while the
// sibling can still read it, even if it arrived during the nested call.
fn _guestHostAllocation() {
    match _guestLoop().get() {
        loopState: Shared<_GuestLoop> => {
            _guestWrite(loopState, state => {
                if state.regions.length > 0 { state.hostEnd = _mark(); }
            });
        },
        null => {}
    }
}

fn _guestNoRefs(edge: u32): bool => false;
fn _guestCrosses(address: u32, count: u32, width: u32, edge: u32): bool {
    if count == 0 || width == 0 { return false; }
    if count > 131072 / width { _invalid(); }
    return address >= edge || count > (edge - address) / width;
}
fn _guestMayTrim(state: &_GuestLoop, offset: u32): bool {
    if state.hostEnd <= offset { return true; }
    const edge = state.origin + offset;
    for (let i = 0; i < state.regions.length; i += 1) {
        if state.regions[i].ticket != 0 && state.regions[i].keeps(edge) { return false; }
    }
    return true;
}
fn _guestMayRewind(offset: u32): bool => match _guestLoop().get() {
    loopState: Shared<_GuestLoop> => _guestRead(loopState, state => _guestMayTrim(state, offset)),
    null => true
};

// Seal the input and result slots before entering the host. An incoming
// cabi_realloc may extend the arena on behalf of *any* suspended operation.
// Reclaim a completed suffix only after checking the live result layouts.
fn _guestAcquire(base: u32, keeps: fn(u32): bool): Shared<_GuestLoop> {
    return _guestReserve(base, _guestCurrentTaskId() ?? u64(0), keeps);
}
fn _guestReserve(base: u32, ticket: u64, keeps: fn(u32): bool): Shared<_GuestLoop> {
    const loopState = _guestLoop().require();
    if ticket == 0 { _invalid(); }
    _guestWrite(loopState, state => {
        state.regions.push(new _GuestRegion { ticket: ticket, base: base, keeps: _guestClone(keeps) });
    });
    return loopState;
}

fn _guestRelease(loopState: &Shared<_GuestLoop>) {
    _guestReleaseTicket(loopState, _guestCurrentTaskId() ?? u64(0));
}
fn _guestReleaseTicket(loopState: &Shared<_GuestLoop>, ticket: u64) {
    _guestWrite(loopState, state => {
        let i = state.regions.length - 1;
        while i >= 0 && state.regions[i].ticket != ticket { i -= 1; }
        if i < 0 || ticket == 0 { _invalid(); }
        state.regions[i].ticket = u64(0);
        while state.regions.length > 0 {
            const last = state.regions.length - 1;
            if state.regions[last].ticket != 0 { break; }
            const base = state.regions[last].base;
            if last == 0 || _guestMayTrim(state, base) {
                if state.hostEnd > base { state.hostEnd = base; }
                unsafe _rewindRaw(base);
            }
            state.regions.pop();
        }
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

fn _guestSuspend(block: bool): u32 {
    const loopState = _guestLoop().require();
    const setId = _guestRead(loopState, state => state.waiting.length == 0 ? u32(0) : state.setId);
    if block { return setId == 0 ? u32(0) : (setId << 4) | 2; }
    if setId != 0 {
        const event = _guestRead(loopState, state => state.event);
        const kind = unsafe _channelPoll(setId, event);
        if kind != 0 { _guestSignal(kind, _load32(event), _load32(event + 4)); }
    }
    return u32(1);
}
fn _guestSignal(kind: u32, handle: u32, payload: u32) {
    if kind == 0 { return; }
    // The Started notification of a lowered subtask is not its result.
    if kind == 1 && payload == 1 { return; }
    const loopState = _guestLoop().require();
    match _guestRemove(loopState, handle) {
        pending: _GuestWaiter => {
            if kind != pending.expected { _invalid(); }
            if kind != 1 { _guestCopyEvent(loopState, handle, payload); }
            if !pending.signal.resolve(payload) { _invalid(); }
        },
        null => { _invalid(); }
    }
}

"#;
