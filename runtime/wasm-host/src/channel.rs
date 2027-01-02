//! Pull-based access to Wasm futures and streams. The host never waits for a
//! future guest call to make progress, and never buffers an unbounded stream.
use crate::{
    Host, Reply,
    limits::{Budget, MAX_REQUEST, MAX_VALUES, number},
    values::{handle_id, real},
};
use serde_json::{Value as Json, json};
use std::{
    collections::VecDeque,
    marker::PhantomData,
    pin::Pin,
    sync::{
        Arc, Mutex,
        atomic::{AtomicUsize, Ordering},
    },
    task::{Context, Poll, Waker},
};
use wasmtime::{
    Result, Store, StoreContextMut, bail,
    component::{FutureConsumer, Lift, Source, StreamConsumer, StreamResult, Type, Val},
    ensure, format_err,
};

#[derive(Default)]
struct Queue {
    values: VecDeque<(Json, usize)>,
    demand: usize,
    closed: bool,
    waiting: Option<Waker>,
    pending: Arc<AtomicUsize>,
    bytes: usize,
}

impl Queue {
    fn push<T: Item>(&mut self, value: T) -> Result<()> {
        ensure!(self.demand > 0, "guest produced more values than requested");
        let cost = std::mem::size_of::<(Json, usize)>().saturating_add(value.extra());
        ensure!(
            self.pending
                .try_update(Ordering::Relaxed, Ordering::Relaxed, |n| n
                    .checked_add(cost)
                    .filter(|&sum| sum <= MAX_REQUEST - 1024))
                .is_ok(),
            "Wasm stream queue exceeds limit"
        );
        self.bytes += cost;
        self.values.push_back((value.json(), cost));
        self.demand -= 1;
        Ok(())
    }

    fn take(&mut self, limit: usize) -> Json {
        let mut items = Vec::with_capacity(limit.min(self.values.len()));
        let mut released = 0;
        for _ in 0..limit {
            let Some((item, cost)) = self.values.pop_front() else {
                break;
            };
            released += cost;
            items.push(item);
        }
        self.bytes -= released;
        self.pending.fetch_sub(released, Ordering::Relaxed);
        Json::Array(items)
    }
}

impl Drop for Queue {
    fn drop(&mut self) {
        self.pending.fetch_sub(self.bytes, Ordering::Relaxed);
    }
}

#[derive(Clone)]
pub(super) struct Reader(Arc<Mutex<Queue>>);

impl Reader {
    fn close(&self) {
        let wake = {
            let mut q = self.0.lock().unwrap();
            q.closed = true;
            q.waiting.take()
        };
        if let Some(w) = wake {
            w.wake();
        }
    }

    fn cancel(&self) {
        self.close();
        let mut q = self.0.lock().unwrap();
        q.pending.fetch_sub(q.bytes, Ordering::Relaxed);
        q.bytes = 0;
        q.values = VecDeque::new();
    }

    fn wake(&self, limit: usize) {
        let wake = {
            let mut q = self.0.lock().unwrap();
            q.demand = limit.saturating_sub(q.values.len());
            q.waiting.take()
        };
        if let Some(w) = wake {
            w.wake();
        }
    }
}

trait Item: Lift + Send + Sync + 'static {
    fn json(self) -> Json;
    // The queue slot covers a serialized scalar. Account separately for
    // variable-length data before turning it into a JSON allocation.
    fn extra(&self) -> usize {
        0
    }
}
macro_rules! item {
    ($($t:ty),*) => { $(impl Item for $t { fn json(self) -> Json { json!(self) } })* };
}
item!(bool, char, i8, u8, i16, u16, i32, u32, i64, u64, ());
impl Item for String {
    fn json(self) -> Json {
        Json::String(self)
    }
    fn extra(&self) -> usize {
        self.len().saturating_mul(6)
    }
}
impl Item for Vec<u8> {
    fn json(self) -> Json {
        Json::Array(self.into_iter().map(Json::from).collect())
    }
    fn extra(&self) -> usize {
        self.len().saturating_mul(std::mem::size_of::<Json>())
    }
}
impl Item for f32 {
    fn json(self) -> Json {
        real(self as f64)
    }
}
impl Item for f64 {
    fn json(self) -> Json {
        real(self)
    }
}

// Vec<()> reports usize::MAX capacity. Bound the canonical lift by the
// demand even for unit payloads, and cap the amount lifted at one time.
struct Batch<T> {
    data: Vec<T>,
    limit: usize,
}
impl<T: Item> wasmtime::component::ReadBuffer<T> for Batch<T> {
    fn extend<I: IntoIterator<Item = T>>(&mut self, iter: I) {
        Extend::extend(&mut self.data, iter);
    }
    fn remaining_capacity(&self) -> usize {
        self.limit - self.data.len()
    }
    fn move_from(&mut self, input: &mut dyn wasmtime::component::WriteBuffer<T>, count: usize) {
        assert!(count <= self.remaining_capacity());
        wasmtime::component::ReadBuffer::move_from(&mut self.data, input, count);
    }
}

struct Sink<T>(Reader, PhantomData<T>);

impl<T> Drop for Sink<T> {
    fn drop(&mut self) {
        self.0.close();
    }
}

fn ensure_progress(count: usize, remaining: usize) -> Result<()> {
    ensure!(
        count > 0 && count <= remaining,
        "invalid Wasm stream read count"
    );
    Ok(())
}

impl<T: Item> StreamConsumer<Budget> for Sink<T> {
    type Item = T;
    fn poll_consume(
        self: Pin<&mut Self>,
        cx: &mut Context<'_>,
        mut store: StoreContextMut<Budget>,
        mut source: Source<'_, T>,
        finish: bool,
    ) -> Poll<Result<StreamResult>> {
        let mut q = self.0.0.lock().unwrap();
        if q.closed {
            return Poll::Ready(Ok(StreamResult::Dropped));
        }
        let available = source.remaining(&mut store)?;
        if available == 0 {
            return Poll::Ready(Ok(StreamResult::Completed));
        }
        if q.demand == 0 {
            if finish {
                return Poll::Ready(Ok(StreamResult::Cancelled));
            }
            q.waiting = Some(cx.waker().clone());
            return Poll::Pending;
        }
        let limit = q.demand.min(available);
        // Lift dynamic payloads individually. Repeated pointers to a large
        // string/list must not bypass the aggregate budget during a lift.
        let chunk = if std::mem::needs_drop::<T>() {
            1
        } else {
            limit
        };
        let mut items = Batch::<T> {
            data: Vec::with_capacity(chunk),
            limit: chunk,
        };
        let mut remaining = limit;
        while remaining > 0 {
            items.limit = remaining.min(chunk);
            source.read(&mut store, &mut items)?;
            ensure_progress(items.data.len(), remaining)?;
            remaining -= items.data.len();
            for item in items.data.drain(..) {
                q.push(item)?;
            }
        }
        Poll::Ready(Ok(StreamResult::Completed))
    }
}

impl<T: Item> FutureConsumer<Budget> for Sink<T> {
    type Item = T;
    fn poll_consume(
        self: Pin<&mut Self>,
        _cx: &mut Context<'_>,
        store: StoreContextMut<Budget>,
        mut source: Source<'_, T>,
        finish: bool,
    ) -> Poll<Result<()>> {
        let mut items = Batch::<T> {
            data: Vec::with_capacity(1),
            limit: 1,
        };
        source.read(store, &mut items)?;
        let mut q = self.0.0.lock().unwrap();
        if let Some(value) = items.data.pop() {
            if !q.closed {
                q.push(value)?;
            }
            q.closed = true;
        } else if !finish {
            return Poll::Ready(Err(format_err!("missing Wasm future result")));
        }
        Poll::Ready(Ok(()))
    }
}

fn attach<T: Item>(store: &mut Store<Budget>, value: &Val, reader: Reader) -> Result<()> {
    let sink = Sink::<T>(reader, PhantomData);
    match value {
        Val::Future(f) => f.clone().try_into_future_reader::<T>()?.pipe(store, sink),
        Val::Stream(s) => s.clone().try_into_stream_reader::<T>()?.pipe(store, sink),
        _ => bail!("expected a future or stream"),
    }
}

// The public dynamic Wasmtime API pipes readers through statically typed
// consumers. For other shapes the store can lazily instantiate a typed adapter.
fn subscribe(store: &mut Store<Budget>, value: &Val, ty: &Type, reader: Reader) -> Result<bool> {
    let payload = match ty {
        Type::Future(t) => t.ty(),
        Type::Stream(t) => t.ty(),
        _ => bail!("expected a future or stream"),
    };
    match payload {
        None => attach::<()>(store, value, reader),
        Some(Type::Bool) => attach::<bool>(store, value, reader),
        Some(Type::Char) => attach::<char>(store, value, reader),
        Some(Type::S8) => attach::<i8>(store, value, reader),
        Some(Type::U8) => attach::<u8>(store, value, reader),
        Some(Type::S16) => attach::<i16>(store, value, reader),
        Some(Type::U16) => attach::<u16>(store, value, reader),
        Some(Type::S32) => attach::<i32>(store, value, reader),
        Some(Type::U32) => attach::<u32>(store, value, reader),
        Some(Type::S64) => attach::<i64>(store, value, reader),
        Some(Type::U64) => attach::<u64>(store, value, reader),
        Some(Type::Float32) => attach::<f32>(store, value, reader),
        Some(Type::Float64) => attach::<f64>(store, value, reader),
        Some(Type::String) => attach::<String>(store, value, reader),
        Some(Type::List(t)) if t.ty() == Type::U8 => attach::<Vec<u8>>(store, value, reader),
        _ => return Ok(false),
    }?;
    Ok(true)
}

impl Host {
    // Drain runnable callbacks with a bounded number of cooperative yields.
    // A writer may wait for input supplied on a later host call.
    pub(super) fn drive(&mut self) -> Result<()> {
        let turn = self
            .store
            .run_concurrent(async |_| std::future::pending::<()>().await);
        if let Some(result) = crate::tasks::pump(turn, 256) {
            result?;
        }
        Ok(())
    }

    pub(super) fn cancel(&mut self, handle: &Json) -> Result<()> {
        let id = handle_id(handle)?;
        if self.handles().tasks.contains_key(&id) {
            self.poll_task(id, true)?;
            return Ok(());
        }
        if self.handles().structured.active(id) {
            self.read_structured(id, true)?;
            return Ok(());
        }
        if let Some(reader) = self.handles_mut().readers.remove(&id) {
            reader.cancel();
            return self.drive();
        }
        crate::values::Handles::drop_value(&mut self.store, handle)
    }

    pub(super) fn poll(&mut self, query: &Json) -> Result<Reply> {
        let id = handle_id(&query["handle"])?;
        let limit = number(query, "limit", 256, MAX_VALUES as u64)? as usize;
        ensure!(limit > 0, "poll limit must be positive");
        if self.handles().tasks.contains_key(&id) {
            return self.poll_task(id, false);
        }
        if self.handles().structured.active(id) {
            return self.read_structured(id, false);
        }
        let reader = if let Some(reader) = self.handles().readers.get(&id) {
            reader.clone()
        } else {
            let (value, ty) = self
                .handles()
                .live
                .get(&id)
                .cloned()
                .ok_or_else(|| format_err!("invalid or expired handle"))?;
            let reader = Reader(Arc::new(Mutex::new(Queue {
                pending: self.handles().queued.clone(),
                demand: limit,
                values: VecDeque::new(),
                closed: false,
                waiting: None,
                bytes: 0,
            })));
            if !subscribe(&mut self.store, &value, &ty, reader.clone())? {
                self.open_structured(id)?;
                return self.read_structured(id, false);
            }
            self.handles_mut().live.remove(&id);
            self.handles_mut().readers.insert(id, reader.clone());
            reader
        };
        reader.wake(limit);
        self.drive()?;
        let mut q = reader.0.lock().unwrap();
        let values = q.take(limit);
        let done = q.closed && q.values.is_empty();
        if done {
            self.handles_mut().readers.remove(&id);
        }
        Ok(Reply::Json(json!({"values": values, "done":done})))
    }
}
