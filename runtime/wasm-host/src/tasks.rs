//! A store owns the invocation, including its argument lifetimes. Polling
//! drives guest work on the caller's thread and never sleeps for a producer.
use crate::{
    Host, Reply,
    limits::MAX_HANDLES,
    values::{Transfers, dispose, next_handle},
};
use futures::channel::oneshot;
use serde_json::{Value as Json, json};
use std::{
    collections::HashSet,
    future::Future,
    pin::pin,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    task::{Context, Poll, Wake, Waker},
};
use wasmtime::{
    Result,
    component::{Func, Type, Val},
    ensure, format_err,
};

// Wasmtime yields cooperatively before executing low-priority callbacks.
// Dropping the run_concurrent future on its first Pending would keep putting
// the callback back on the same queue. Repoll that *same* future on a wake,
// and stop immediately when it needs a producer outside the current turn.
struct Ready(AtomicBool);

impl Wake for Ready {
    fn wake(self: Arc<Self>) {
        self.wake_by_ref();
    }
    fn wake_by_ref(self: &Arc<Self>) {
        self.0.store(true, Ordering::Release);
    }
}

pub(super) fn pump<F: Future>(future: F, turns: usize) -> Option<F::Output> {
    let ready = Arc::new(Ready(AtomicBool::new(false)));
    let waker = Waker::from(ready.clone());
    let mut cx = Context::from_waker(&waker);
    let mut future = pin!(future);
    for _ in 0..turns {
        if let Poll::Ready(out) = future.as_mut().poll(&mut cx) {
            return Some(out);
        }
        if !ready.0.swap(false, Ordering::AcqRel) {
            break;
        }
    }
    None
}

// There is no external executor or OS I/O in this host. A synchronous
// request that cannot advance must not park the application thread. Dropping
// a call future does not cancel the guest in Wasmtime 52. Quarantine the
// store so that a later unrelated request cannot resume that abandoned call.
pub(super) fn sync<T>(
    store: &mut wasmtime::Store<crate::Budget>,
    operation: impl AsyncFnOnce(&mut wasmtime::Store<crate::Budget>) -> Result<T>,
) -> Result<T> {
    if let Some(value) = pump(operation(store), 65_536) {
        return value;
    }
    store.data_mut().stalled = true;
    Err(format_err!(
        "synchronous Wasm request stalled; close the host and use startCall for pending work"
    ))
}

pub(super) struct Task {
    pub borrowed: HashSet<u64>,
    completion: oneshot::Receiver<Result<Vec<Val>>>,
    types: Vec<Type>,
}

impl Host {
    pub(super) fn start_task(
        &mut self,
        f: Func,
        params: Vec<Val>,
        transfers: Transfers,
        types: Vec<Type>,
        direct: bool,
    ) -> Result<Reply> {
        ensure!(
            self.handles.tasks.len() < 32,
            "too many unfinished component calls"
        );
        ensure!(
            self.handles.count() - transfers.moved.len() < MAX_HANDLES,
            "too many live component handles"
        );
        let id = next_handle()?;
        let (tx, completion) = oneshot::channel();
        let mut results = vec![Val::Bool(false); types.len()];
        if direct {
            // Synchronous live links must stay out of the async event loop.
            // The call has no suspension point, so buffer its result now.
            let outcome = f.call(&mut self.store, &params, &mut results);
            let _ = tx.send(outcome.map(|()| results));
        } else {
            // spawn queues the operation. It cannot run before the next
            // run_concurrent, so failure leaves all arguments with their caller.
            let _join = self.store.spawn(async move |store| {
                let outcome = f.call_concurrent(store, &params, &mut results).await;
                let _ = tx.send(outcome.map(|()| results));
                Ok(())
            })?;
        }
        let borrowed = self.handles.move_into_call(transfers);
        self.handles.tasks.insert(
            id,
            Task {
                borrowed,
                completion,
                types,
            },
        );
        Ok(Reply::Json(json!([{"kind":"task","$handle":id}])))
    }

    pub(super) fn poll_task(&mut self, id: u64, discard: bool) -> Result<Reply> {
        self.drive()?;
        let mut task = self
            .handles
            .tasks
            .remove(&id)
            .ok_or_else(|| format_err!("expired task"))?;
        let next = task
            .completion
            .try_recv()
            .map_err(|_| format_err!("interrupted component task"))?;
        let Some(result) = next else {
            // Wasmtime cannot cancel a single in-flight component call.
            // Keep its borrows pinned even if discard was requested.
            self.handles.tasks.insert(id, task);
            ensure!(
                !discard,
                "component call is pending; poll it or close its store"
            );
            return Ok(Reply::Json(json!({"done":false,"values":[]})));
        };
        let values = result?;
        if discard {
            for value in values {
                dispose(&mut self.store, value);
            }
            return Ok(Reply::Json(Json::Null));
        }
        let values = self.lift_results(values, task.types.into_iter(), false)?;
        Ok(Reply::Json(json!({"done":true,"values":values})))
    }
}
