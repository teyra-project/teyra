/* One cooperative executor per wasm32 instance. Freestanding guests use
 * the checked value routines and the same libc allocator as strings and
 * arrays. Only WASI commands with deadlines import poll_oneoff. */
#include <stddef.h>
#include <stdint.h>

extern void *calloc(size_t, size_t);
extern void free(void *);
extern _Noreturn void vr_fail(int32_t);

typedef void (*Clone)(void *, const void *, void *);
typedef void (*Drop)(void *, void *);
typedef struct {
    uint64_t width;
    Clone clone;
    Drop drop;
} Type;
typedef struct {
    uint32_t len;
    union { uint32_t capacity; uintptr_t drop_next; };
    uint32_t width;
    unsigned char *data;
    union { Clone clone; uint32_t drop_index; };
    Drop drop;
} Array;
_Static_assert(sizeof(Type) == 16 && offsetof(Type, drop) == 12, "wasm32 descriptor");
_Static_assert(sizeof(Array) == 24 && offsetof(Array, data) == 12, "wasm32 array");

static void *allocate(size_t count, size_t width) {
    if (count && width > SIZE_MAX / count) vr_fail(4);
    void *value = calloc(count ? count : 1, width ? width : 1);
    if (!value) vr_fail(4);
    return value;
}

void *vr_coro_alloc(uint64_t bytes) {
    if (bytes > SIZE_MAX) vr_fail(4);
    return allocate(1, (size_t)bytes);
}
void vr_coro_free(void *frame) { free(frame); }

/* std/hash forwards wide integers and explicit handles to hashPrimitive.
 * Wasm integer storage is already little-endian. A handle contributes one
 * zero-extended word, without touching the possibly expired payload. */
static uint64_t rotate64(uint64_t x, unsigned n) { return (x << n) | (x >> (64 - n)); }
static void sip_round(uint64_t *a, uint64_t *b, uint64_t *c, uint64_t *d) {
    *a += *b; *c += *d;
    *b = rotate64(*b, 13) ^ *a; *d = rotate64(*d, 16) ^ *c; *a = rotate64(*a, 32);
    *c += *b; *a += *d;
    *b = rotate64(*b, 17) ^ *c; *d = rotate64(*d, 21) ^ *a; *c = rotate64(*c, 32);
}
uint64_t vr_hash_key(const void *slot, int32_t kind, int32_t width, uint64_t k0, uint64_t k1) {
    if (!slot) vr_fail(5);
    uint64_t words[3];
    unsigned count;
    if (kind == 6 && width == 8) {
        uintptr_t handle;
        __builtin_memcpy(&handle, slot, sizeof(handle));
        words[0] = handle;
        count = 1;
    } else if (kind == 0 && width == 16) {
        __builtin_memcpy(words, slot, 16);
        count = 2;
    } else {
        vr_fail(5);
    }
    words[count] = (uint64_t)width << 56;
    uint64_t a = UINT64_C(0x736f6d6570736575) ^ k0, b = UINT64_C(0x646f72616e646f6d) ^ k1;
    uint64_t c = UINT64_C(0x6c7967656e657261) ^ k0, d = UINT64_C(0x7465646279746573) ^ k1;
    for (unsigned i = 0; i <= count; ++i) {
        d ^= words[i];
        for (unsigned j = 0; j < 2; ++j) sip_round(&a, &b, &c, &d);
        a ^= words[i];
    }
    c ^= 255;
    for (unsigned i = 0; i < 4; ++i) sip_round(&a, &b, &c, &d);
    return a ^ b ^ c ^ d;
}

/* A cell keeps its implicit weak reference until its payload is destroyed.
 * Drain cascading releases iteratively, even when a descriptor drops the
 * last reference to a second cell through an array or closure. */
typedef struct Shared {
    const Type *type;
    uint32_t strong, weak;
    int32_t borrowed;
    struct Shared *next;
    _Alignas(8) unsigned char data[];
} Shared;
static Shared *releasing;
static int dropping;

Shared *vr_shared_new(const Type *type) {
    if (!type || !type->clone || !type->drop || type->width > SIZE_MAX - sizeof(Shared)) vr_fail(4);
    Shared *cell = allocate(1, sizeof(Shared) + (size_t)type->width);
    cell->type = type;
    cell->strong = cell->weak = 1;
    return cell;
}
void *vr_shared_data(Shared *cell) {
    if (!cell || !cell->strong) vr_fail(12);
    return cell->data;
}
Shared *vr_shared_clone(Shared *cell) {
    if (cell) {
        if (!cell->strong || cell->strong == UINT32_MAX) vr_fail(12);
        cell->strong++;
    }
    return cell;
}
Shared *vr_shared_clone_in(Shared *cell, void *work) {
    (void)work;
    return vr_shared_clone(cell);
}
Shared *vr_weak_clone(Shared *cell) {
    if (cell) {
        if (!cell->weak || cell->weak == UINT32_MAX) vr_fail(12);
        cell->weak++;
    }
    return cell;
}
Shared *vr_weak_clone_in(Shared *cell, void *work) {
    (void)work;
    return vr_weak_clone(cell);
}
Shared *vr_weak_upgrade(Shared *cell) {
    return cell && cell->strong ? vr_shared_clone(cell) : NULL;
}
void vr_weak_drop(Shared *cell) {
    if (!cell) return;
    if (!cell->weak) vr_fail(12);
    if (--cell->weak == 0) {
        if (cell->strong) vr_fail(12);
        free(cell);
    }
}
void vr_weak_drop_in(Shared *cell, void *work) {
    (void)work;
    vr_weak_drop(cell);
}
void vr_shared_drop(Shared *cell) {
    if (!cell) return;
    if (!cell->strong) vr_fail(12);
    if (--cell->strong) return;
    if (cell->borrowed) vr_fail(12);
    cell->next = releasing;
    releasing = cell;
    if (dropping) return;
    dropping = 1;
    while (releasing) {
        Shared *item = releasing;
        releasing = item->next;
        item->type->drop(item->data, NULL);
        vr_weak_drop(item);
    }
    dropping = 0;
}
void vr_shared_drop_in(Shared *cell, void *work) {
    (void)work;
    vr_shared_drop(cell);
}
void *vr_shared_borrow(Shared *cell, int32_t writing) {
    if (!cell || !cell->strong) vr_fail(12);
    if (writing ? cell->borrowed != 0 : cell->borrowed < 0) vr_fail(11);
    if (cell->borrowed == INT32_MAX) vr_fail(4);
    vr_shared_clone(cell);
    cell->borrowed = writing ? -1 : cell->borrowed + 1;
    return cell->data;
}
void vr_shared_end(Shared *cell, int32_t writing) {
    if (!cell || (writing ? cell->borrowed != -1 : cell->borrowed <= 0)) vr_fail(12);
    cell->borrowed = writing ? 0 : cell->borrowed - 1;
    vr_shared_drop(cell);
}

/* LLVM represents a function value as {ptr, ptr}. Only eight bytes are
 * present in a wasm32 argument slot, despite its two-cell storage descriptor.
 * Hold the actual code/environment pair and use the descriptor for drop. */
typedef struct {
    union {
        _Bool (*poll)(void *);
        int32_t (*step)(void *);
        void (*finish)(void *);
        void (*observe)(void *, uint64_t);
    } code;
    void *environment;
} Function;
typedef struct {
    _Alignas(8) Function value;
    const Type *type;
} Callback;
_Static_assert(sizeof(Function) == 8 && offsetof(Function, environment) == 4, "wasm32 callback");

static Callback take_callback(const Type *type, const void *source) {
    if (!type || type->width != 16 || !type->drop || !source) vr_fail(15);
    Callback callback = { .type = type };
    __builtin_memcpy(&callback.value, source, sizeof(Function));
    if (!callback.value.code.finish) vr_fail(7);
    return callback;
}
static void release_callback(Callback *callback) {
    callback->type->drop(&callback->value, NULL);
    *callback = (Callback){0};
}

/* Context keys never alias task ids or dynamically allocated keys. The
 * static descriptor address is stable for the life of this instance. */
#define LOCAL (UINT64_C(1) << 63)
#define SYNC (UINT64_C(1) << 62)
#define TYPED (UINT64_C(1) << 61)
static uint64_t next_id = 1;
uint64_t vr_context_key(void) {
    if (next_id >= TYPED) vr_fail(4);
    return next_id++;
}
uint64_t vr_context_type_key(const Type *type) {
    if (!type || !type->drop || !type->clone) vr_fail(14);
    return TYPED | (uintptr_t)type;
}
uint64_t vr_context_type_local_key(const Type *type) { return LOCAL | vr_context_type_key(type); }
uint64_t vr_context_type_sync_key(const Type *type) { return SYNC | vr_context_type_local_key(type); }

typedef struct Frame {
    struct Frame *previous;
    uint64_t id;
    Shared *cell;
} Frame;
typedef struct Default {
    Frame frame;
    Callback cleanup;
    struct Default *next;
    int closing;
} Default;
_Static_assert(sizeof(Frame) <= 24 && _Alignof(Frame) <= 8, "guest context scratch slot");
static Frame *context;
static Default *defaults;
static int defaults_closing;

void vr_context_enter(Frame *frame, uint64_t id, Shared *cell) {
    if (!frame || !id) vr_fail(14);
    *frame = (Frame){context, id, vr_shared_clone(cell)};
    context = frame;
}
void vr_context_leave(Frame *frame) {
    if (!frame || frame != context) vr_fail(14);
    context = frame->previous;
    vr_shared_drop(frame->cell);
}
int32_t vr_context_init_default(uint64_t id, Shared *cell, const Type *type, void *source) {
    if (!id || !cell || !cell->strong) vr_fail(14);
    Callback cleanup = take_callback(type, source);
    int exists = defaults_closing || (id & LOCAL) != 0;
    for (Default *entry = defaults; entry && !exists; entry = entry->next) exists = entry->frame.id == id;
    if (exists) {
        release_callback(&cleanup);
        return 0;
    }
    Default *entry = allocate(1, sizeof(Default));
    entry->frame = (Frame){defaults ? &defaults->frame : NULL, id, vr_shared_clone(cell)};
    entry->cleanup = cleanup;
    entry->next = defaults;
    defaults = entry;
    return 1;
}
int32_t vr_context_clear_default(uint64_t id) {
    if (!id) vr_fail(14);
    if (defaults_closing) return 0;
    Default *entry = defaults;
    while (entry && entry->frame.id != id) entry = entry->next;
    if (!entry || entry->closing) return 0;
    entry->closing = 1;
    Frame *before = context;
    entry->cleanup.value.code.finish(entry->cleanup.value.environment);
    if (context != before) vr_fail(14);
    Default **link = &defaults, *parent = NULL;
    while (*link && *link != entry) {
        parent = *link;
        link = &parent->next;
    }
    if (!*link) vr_fail(14);
    *link = entry->next;
    if (parent) parent->frame.previous = entry->frame.previous;
    release_callback(&entry->cleanup);
    vr_shared_drop(entry->frame.cell);
    free(entry);
    return 1;
}
static Frame *find_binding(Frame *head, uint64_t id) {
    while (head && head->id != id) head = head->previous;
    return head;
}
static Frame *lookup(uint64_t id, const Type *type) {
    if (!id || !type) vr_fail(14);
    Frame *frame = find_binding(context, id);
    if (!frame && defaults) frame = find_binding(&defaults->frame, id);
    if (!frame || !frame->cell) return NULL;
    if (!frame->cell->strong || frame->cell->type != type) vr_fail(14);
    return frame;
}
Shared *vr_context_lookup(uint64_t id, const Type *type) {
    Frame *frame = lookup(id, type);
    return frame ? frame->cell : NULL;
}
void vr_context_assign(uint64_t id, const Type *type, const void *value) {
    Frame *frame = lookup(id, type);
    if (!frame || !value) vr_fail(14);
    Shared *old = frame->cell;
    if (old->borrowed) vr_fail(11);
    frame->cell = vr_shared_new(type);
    __builtin_memcpy(frame->cell->data, value, (size_t)type->width);
    vr_shared_drop(old);
}
int32_t vr_execution_can_run(void) {
    for (Frame *frame = context; frame; frame = frame->previous) if (frame->id & SYNC) return 0;
    return 1;
}
static Frame *capture(void) {
    Frame *head = NULL, **tail = &head;
    for (int chain = 0; chain < 2; chain++) {
        Frame *start = chain ? (defaults ? &defaults->frame : NULL) : context;
        for (Frame *frame = start; frame; frame = frame->previous) {
            if ((frame->id & LOCAL) || find_binding(head, frame->id)) continue;
            *tail = allocate(1, sizeof(Frame));
            (*tail)->id = frame->id;
            (*tail)->cell = vr_shared_clone(frame->cell);
            tail = &(*tail)->previous;
        }
    }
    return head;
}
static void release_bindings(Frame *frame) {
    while (frame) {
        Frame *next = frame->previous;
        vr_shared_drop(frame->cell);
        free(frame);
        frame = next;
    }
}

/* The ready queue holds runnable jobs only. A yielded job returns at its
 * tail. A pending job is parked until an explicit wake. Cancellation uses a
 * separate queue so finish hooks can cancel their own children iteratively. */
typedef struct Finalizer {
    struct Finalizer *next;
    uint64_t registration;
    Callback callback;
} Finalizer;
typedef struct Task {
    struct Task *all_next, *next, *previous, *cancel_next;
    struct Task *capture_owner;
    unsigned captures;
#ifdef TEYRA_WASI_TIMERS
    struct Task *timer_previous, *timer_next;
    uint64_t deadline;
#endif
    uint64_t id, trigger;
    Frame *bindings;
    Finalizer *first, *last;
    Callback callback;
    enum { QUEUED, RUNNING, WAITING, FINISHING, CAPTURE_WAIT } state;
    int stepping, cancelled, woken;
} Task;

static Task *tasks, *first, *last, *current, *cancel_head, *cancel_tail, *capture_owner;
static unsigned constructing;
static int draining, running;
static Callback observer;

static Task *find_task(uint64_t id) {
    for (Task *task = tasks; task; task = task->all_next) if (task->id == id) return task;
    return NULL;
}
static void enqueue(Task *task) {
    task->state = QUEUED;
    task->previous = last;
    task->next = NULL;
    if (last) last->next = task;
    else first = task;
    last = task;
}
static void unqueue(Task *task) {
    if (task->previous) task->previous->next = task->next;
    else first = task->next;
    if (task->next) task->next->previous = task->previous;
    else last = task->previous;
    task->next = task->previous = NULL;
}

#ifdef TEYRA_WASI_TIMERS
/* WASI Preview 1, wasm32. Keep this ABI independent of libc headers.
 * Subscribe to one relative monotonic clock per wait. The runtime never
 * passes a pointer to a task or user value through host-owned userdata. */
typedef struct {
    uint64_t userdata;
    uint8_t kind, tag_padding[7];
    uint32_t clock, clock_padding;
    uint64_t timeout, precision;
    uint16_t flags;
    uint8_t padding[6];
} ClockSubscription;
typedef struct {
    uint64_t userdata;
    uint16_t error;
    uint8_t kind, unused[21];
} ClockEvent;
_Static_assert(sizeof(ClockSubscription) == 48 && offsetof(ClockSubscription, kind) == 8 &&
               offsetof(ClockSubscription, clock) == 16 && offsetof(ClockSubscription, timeout) == 24 &&
               offsetof(ClockSubscription, precision) == 32 && offsetof(ClockSubscription, flags) == 40,
               "WASI Preview 1 clock subscription");
_Static_assert(sizeof(ClockEvent) == 32 && offsetof(ClockEvent, error) == 8 && offsetof(ClockEvent, kind) == 10,
               "WASI Preview 1 clock event");
__attribute__((import_module("wasi_snapshot_preview1"), import_name("poll_oneoff")))
extern int32_t teyra_wasi_poll(const ClockSubscription *, ClockEvent *, uint32_t, uint32_t *);
extern uint64_t vr_time_monotonic(void);

/* Only parked jobs retain deadlines. Disarm in constant time on explicit
 * wake, cancellation or destruction. Preserve FIFO order at equal times. */
static Task *timers, *timers_last;
static void disarm(Task *task) {
    if (!task->deadline) return;
    if (task->timer_previous) task->timer_previous->timer_next = task->timer_next;
    else timers = task->timer_next;
    if (task->timer_next) task->timer_next->timer_previous = task->timer_previous;
    else timers_last = task->timer_previous;
    task->deadline = 0;
    task->timer_previous = task->timer_next = NULL;
}
int32_t vr_task_deadline(uint64_t deadline) {
    if (!current || current->state != RUNNING || current->cancelled) return 1;
    disarm(current);
    if (vr_time_monotonic() >= deadline) return 1;
    Task *before = timers_last;
    while (before && before->deadline > deadline) before = before->timer_previous;
    current->deadline = deadline;
    current->timer_previous = before;
    current->timer_next = before ? before->timer_next : timers;
    if (current->timer_next) current->timer_next->timer_previous = current;
    else timers_last = current;
    if (before) before->timer_next = current;
    else timers = current;
    return 0;
}
static void ready_timers(void) {
    if (!timers) return;
    uint64_t now = vr_time_monotonic();
    while (timers && timers->deadline <= now) {
        Task *task = timers;
        disarm(task);
        if (task->state == WAITING) enqueue(task);
        else if (task->state == RUNNING) task->woken = 1;
        else vr_fail(15);
    }
}
#else
static void disarm(Task *task) { (void)task; }
static void ready_timers(void) {}
#endif

#ifdef __wasi__
int32_t vr_task_wait(void) {
    if (running || current || constructing || draining || !vr_execution_can_run()) return -1;
#ifdef TEYRA_WASI_TIMERS
    while (!first && timers) {
        uint64_t now = vr_time_monotonic();
        if (now < timers->deadline) {
            ClockSubscription subscription = {
                .userdata = 1, .clock = 1, .timeout = timers->deadline - now, .precision = 1
            };
            ClockEvent event = {0};
            uint32_t count = 0;
            int32_t status = teyra_wasi_poll(&subscription, &event, 1, &count);
            if (status == 27) continue; /* EINTR */
            if (status || count != 1 || event.userdata != 1 || event.kind || event.error) vr_fail(16);
        }
        /* A host can round a relative timeout down. Always recheck the
         * monotonic clock before scheduling a sleeping continuation. */
        ready_timers();
    }
#endif
    return first != NULL;
}
#endif

typedef struct { Task *task; Frame *context; } Activation;
static Activation enter(Task *task) {
    Activation previous = {current, context};
    current = task;
    context = task->bindings;
    return previous;
}
static void leave(Task *task, Activation previous) {
    if (current != task || context != task->bindings) vr_fail(15);
    current = previous.task;
    context = previous.context;
}
/* A capture loan retains only its actual owner. Unrelated cancellations
 * and ordinary by-value Futures keep their original queue order. */
void vr_task_borrow_capture(void) {
    if (!constructing || capture_owner || !current || current->state != RUNNING) vr_fail(15);
    capture_owner = current;
}
static void queue_cancel(Task *task) {
    task->cancel_next = NULL;
    if (cancel_tail) cancel_tail->cancel_next = task;
    else cancel_head = task;
    cancel_tail = task;
}
void vr_task_construct_enter(void);
void vr_task_construct_leave(void);
int32_t vr_task_cancel(uint64_t id);
static void drain_cancellations(void);
static void destroy(Task *task) {
    int resume = task->state == CAPTURE_WAIT;
    if (!resume) {
        disarm(task);
        if (task->state == QUEUED) unqueue(task);
        Task **link = &tasks;
        while (*link && *link != task) link = &(*link)->all_next;
        if (!*link) vr_fail(15);
        *link = task->all_next;
        task->state = FINISHING;
        task->cancelled = 1;
    } else if (task->captures) vr_fail(15);
    Activation previous = enter(task);
    if (!resume) {
        while (task->first) {
            Finalizer *hook = task->first;
            task->first = hook->next;
            hook->callback.value.code.finish(hook->callback.value.environment);
            release_callback(&hook->callback);
            free(hook);
        }
        if (task->captures) {
            leave(task, previous);
            task->state = CAPTURE_WAIT;
            vr_task_construct_enter();
            for (Task *child = tasks; child; child = child->all_next) {
                if (child->capture_owner == task && !child->cancelled) vr_task_cancel(child->id);
            }
            vr_task_construct_leave();
            return;
        }
    }
    Task *owner = task->capture_owner;
    /* The coroutine's environment drop runs cleanup for its suspension point. */
    release_callback(&task->callback);
    leave(task, previous);
    release_bindings(task->bindings);
    free(task);
    if (owner) {
        if (!owner->captures) vr_fail(15);
        if (--owner->captures == 0 && owner->state == CAPTURE_WAIT) {
            queue_cancel(owner);
            drain_cancellations();
        }
    }
}
static void drain_cancellations(void) {
    if (constructing || draining) return;
    draining = 1;
    while (cancel_head) {
        Task *task = cancel_head;
        cancel_head = task->cancel_next;
        if (!cancel_head) cancel_tail = NULL;
        destroy(task);
    }
    draining = 0;
}
void vr_task_construct_enter(void) {
    if (constructing == UINT32_MAX) vr_fail(15);
    constructing++;
}
void vr_task_construct_leave(void) {
    if (!constructing || capture_owner) vr_fail(15);
    constructing--;
    drain_cancellations();
}
int32_t vr_task_observe(const Type *type, void *source) {
    Callback callback = take_callback(type, source);
    if (defaults_closing || observer.type) {
        release_callback(&callback);
        return 0;
    }
    observer = callback;
    return 1;
}
static uint64_t spawn(const Type *type, const void *source, int stepping) {
    if (defaults_closing) vr_fail(15);
    Task *task = allocate(1, sizeof(Task));
    uint64_t id = task->id = vr_context_key();
    task->trigger = current ? current->id : 0;
    if (capture_owner) {
        if (!stepping || capture_owner != current || current->captures == UINT32_MAX) vr_fail(15);
        task->capture_owner = capture_owner;
        capture_owner = NULL;
        current->captures++;
    }
    task->callback = take_callback(type, source);
    task->stepping = stepping;
    task->bindings = capture();
    task->all_next = tasks;
    tasks = task;
    enqueue(task);
    if (observer.type) observer.value.code.observe(observer.value.environment, id);
    return id;
}
uint64_t vr_task_spawn(const Type *type, const void *source) { return spawn(type, source, 0); }
uint64_t vr_task_spawn_step(const Type *type, const void *source) { return spawn(type, source, 1); }
uint64_t vr_task_current(void) { return current ? current->id : 0; }
uint64_t vr_task_trigger(void) { return current ? current->trigger : 0; }
int32_t vr_task_ready(void) {
    ready_timers();
    return first != NULL;
}
int32_t vr_task_pending(uint64_t id) {
    for (Task *task = tasks; task; task = task->all_next) {
        if (!task->cancelled && (!id || id == task->id)) return 1;
    }
    return 0;
}
int32_t vr_task_wake(uint64_t id) {
    Task *task = find_task(id);
    if (!task || task->cancelled) return 0;
    disarm(task);
    if (task->state == WAITING) enqueue(task);
    else if (task->state == RUNNING) task->woken = 1;
    return 1;
}
int32_t vr_task_cancel(uint64_t id) {
    Task *task = find_task(id);
    if (!task || task->cancelled) return 0;
    disarm(task);
    task->cancelled = 1;
    if (task->state == RUNNING) return 1;
    queue_cancel(task);
    drain_cancellations();
    return 1;
}
uint64_t vr_task_on_finish(uint64_t id, const Type *type, void *source) {
    Callback callback = take_callback(type, source);
    Task *task = find_task(id);
    if (!task || task->cancelled) {
        release_callback(&callback);
        return 0;
    }
    Finalizer *hook = allocate(1, sizeof(Finalizer));
    hook->registration = vr_context_key();
    hook->callback = callback;
    if (task->last) task->last->next = hook;
    else task->first = hook;
    task->last = hook;
    return hook->registration;
}
int32_t vr_task_remove_finish(uint64_t id, uint64_t registration) {
    Task *task = find_task(id);
    if (!task || !registration) return 0;
    Finalizer *previous = NULL;
    for (Finalizer *hook = task->first; hook; previous = hook, hook = hook->next) {
        if (hook->registration != registration) continue;
        if (previous) previous->next = hook->next;
        else task->first = hook->next;
        if (task->last == hook) task->last = previous;
        release_callback(&hook->callback);
        free(hook);
        return 1;
    }
    return 0;
}
int32_t vr_task_run(int32_t limit) {
    if (running || current || constructing || draining || limit < 0) return -1;
    if (!vr_execution_can_run()) return -2;
    running = 1;
    ready_timers();
    int32_t count = 0;
    while (first && count < limit) {
        Task *task = first;
        unqueue(task);
        task->state = RUNNING;
        task->woken = 0;
        Activation previous = enter(task);
        Function callback = task->callback.value;
        int32_t step = task->stepping ? callback.code.step(callback.environment)
                                    : (callback.code.poll(callback.environment) ? 1 : 2);
        if (step < 0 || step > 2) vr_fail(15);
        leave(task, previous);
        count++;
        if (step == 1 || task->cancelled) destroy(task);
        else if (step == 2 || task->woken) {
            disarm(task);
            enqueue(task);
        }
        else task->state = WAITING;
        ready_timers();
    }
    running = 0;
    return count;
}

/* The inline LLVM value runtime supplies these checked operations. Removing
 * and splicing transfer whole padded slots, including any owned values. */
extern Array *vr_arr_new(const void *, uint64_t, uint64_t, Clone, Drop);
extern void vr_arr_reserve(Array *, int32_t);

/* Dynamic interfaces store their implementation separately from the
 * vtable. Only owned data has a header: cloning a borrowed interface must
 * use the descriptor supplied by the vtable, never probe before the data. */
typedef struct {
    const Type *type;
    uintptr_t drop_next;
    _Alignas(8) unsigned char data[];
} Box;
_Static_assert(offsetof(Box, data) == 8 && _Alignof(Array) >= 2, "wasm32 ownership links");

static Box *box_header(void *data) {
    return (Box *)((unsigned char *)data - offsetof(Box, data));
}
void *vr_box_new(const Type *type) {
    if (!type || !type->clone || !type->drop || type->width > SIZE_MAX - sizeof(Box)) vr_fail(4);
    Box *box = allocate(1, sizeof(Box) + (size_t)type->width);
    box->type = type;
    return box->data;
}
void vr_box_forget(void *data) {
    if (data) free(box_header(data));
}

/* Arrays and erased implementations can contain each other. Drain their
 * jobs together so nested values never recurse through the wasm stack.
 * Process one array element per turn to bound work space on wide lists. */
typedef struct {
    const void *source;
    void *target;
    const Type *boxed; /* NULL for an array */
    size_t offset;
} ValueJob;
typedef struct {
    ValueJob *items;
    size_t len, cap;
    ValueJob local[8];
} ValueQueue;

/* Aggregate wrappers pass a zeroed context or NULL. Only the descriptor
 * callbacks inside a walk pass a context with a live first slot. */
typedef struct { ValueQueue *copies; uintptr_t drops; } ValueWalk;
typedef struct { ValueWalk *active; } ValueContext;

static void enqueue_value(ValueQueue *work, ValueJob job) {
    if (work->len == work->cap) {
        if (work->cap > SIZE_MAX / sizeof(ValueJob) / 2) vr_fail(4);
        ValueJob *items = allocate(work->cap * 2, sizeof(ValueJob));
        __builtin_memcpy(items, work->items, work->len * sizeof(ValueJob));
        if (work->items != work->local) free(work->items);
        work->items = items;
        work->cap *= 2;
    }
    work->items[work->len++] = job;
}

static void release_array(Array *array) {
    free(array->data);
    free(array);
}

static void walk_clone(ValueJob root, ValueContext *parent) {
    if (parent && parent->active) {
        if (!parent->active->copies) vr_fail(8);
        enqueue_value(parent->active->copies, root);
        return;
    }
    ValueQueue work = {0};
    work.items = work.local;
    work.cap = sizeof(work.local) / sizeof(work.local[0]);
    ValueWalk active = {&work, 0};
    ValueContext context = {&active};
    enqueue_value(&work, root);
    while (work.len) {
        // A callback can reallocate the queue. Keep the active job by value.
        ValueJob job = work.items[--work.len];
        if (job.boxed) {
            job.boxed->clone(job.target, job.source, &context);
            continue;
        }
        Array *array = job.target;
        const Array *source = job.source;
        const size_t offset = job.offset;
        job.offset += array->width;
        if (job.offset < array->width * array->len) enqueue_value(&work, job);
        void *slot = array->data + offset;
        array->clone(slot, source->data + offset, &context);
    }
    if (work.items != work.local) free(work.items);
}

/* A uniquely owned array no longer needs its capacity or clone callback
 * while being destroyed. Reuse those words to resume after each child in
 * the original order. The aligned box prefix holds its own next link. */
static void walk_drop(uintptr_t value, ValueContext *parent) {
    ValueWalk local = {0};
    ValueWalk *work = parent && parent->active ? parent->active : &local;
    if (work->copies) vr_fail(8);
    if (value & 1) {
        ((Box *)(value & ~(uintptr_t)1))->drop_next = work->drops;
    } else {
        Array *array = (Array *)value;
        array->drop_next = work->drops;
        array->drop_index = 0;
    }
    work->drops = value;
    if (work != &local) return;
    ValueContext context = {work};
    while (work->drops) {
        const uintptr_t head = work->drops;
        if (head & 1) {
            Box *box = (Box *)(head & ~(uintptr_t)1);
            work->drops = box->drop_next;
            box->type->drop(box->data, &context);
            free(box);
        } else {
            Array *array = (Array *)head;
            if (array->drop_index == array->len) {
                work->drops = array->drop_next;
                release_array(array);
            } else {
                const size_t offset = array->width * array->drop_index++;
                array->drop(array->data + offset, &context);
            }
        }
    }
}

void *vr_box_clone_in(const void *data, const Type *type, ValueContext *context) {
    if (!data) return NULL;
    void *copy = vr_box_new(type);
    walk_clone((ValueJob){data, copy, type, 0}, context);
    return copy;
}
void vr_box_drop_in(void *data, ValueContext *context) {
    if (data) walk_drop((uintptr_t)box_header(data) | 1, context);
}

/* Only Owned handles carry their own descriptor. Erased borrows keep
 * using vr_box_clone_in with the descriptor from their checked vtable. */
void *vr_box_clone_self_in(const void *data, ValueContext *context) {
    if (!data) return NULL;
    const Box *box = (const Box *)((const unsigned char *)data - offsetof(Box, data));
    return vr_box_clone_in(data, box->type, context);
}
void *vr_box_clone_self(const void *data) {
    return vr_box_clone_self_in(data, NULL);
}
void vr_box_drop(void *data) {
    vr_box_drop_in(data, NULL);
}

/* The outer callback runs inline. Nested submissions own their moved
 * payload and capture inheritable cells at submission, not at delivery. */
typedef void *(*DispatchCallback)(void *);
typedef struct Dispatch {
    struct Dispatch *next;
    void *work;
    DispatchCallback callback;
    Frame *bindings;
} Dispatch;

static Dispatch *dispatch_head, *dispatch_tail;
static Frame *dispatch_origin;
static int dispatch_running;

extern void *vr_str_new(const uint16_t *, uint64_t);
extern void vr_str_drop(void *);

static void *dispatch_error(const char *message) {
    uint16_t units[96];
    size_t count = 0;
    while (message[count]) {
        if (count == sizeof(units) / sizeof(units[0])) vr_fail(19);
        units[count] = (unsigned char)message[count];
        ++count;
    }
    return vr_str_new(units, count);
}

static void release_dispatch(Dispatch *job) {
    vr_box_drop_in(job->work, NULL);
    release_bindings(job->bindings);
    free(job);
}

int32_t vr_dispatch_begin(void) {
    if (dispatch_running) return 0;
    if (dispatch_head || dispatch_tail) vr_fail(19);
    dispatch_running = 1;
    dispatch_origin = context;
    return 1;
}

void *vr_dispatch_push(const Type *type, void *work, DispatchCallback callback) {
    if (!dispatch_running || !callback || !type || !type->drop || !work) vr_fail(19);
    if (!vr_execution_can_run()) {
        type->drop(work, NULL);
        return dispatch_error("cannot defer dispatch inside synchronous context");
    }
    Dispatch *job = allocate(1, sizeof(Dispatch));
    job->callback = callback;
    job->work = vr_box_new(type);
    __builtin_memcpy(job->work, work, (size_t)type->width);
    job->bindings = capture();
    if (dispatch_tail) dispatch_tail->next = job;
    else dispatch_head = job;
    dispatch_tail = job;
    return NULL;
}

void *vr_dispatch_finish(const Type *type, void *work, void *first) {
    if (!dispatch_running || context != dispatch_origin || !type || !type->drop || !work) vr_fail(19);
    type->drop(work, NULL);
    size_t count = 1;
    while (dispatch_head) {
        if (count++ >= 10000) {
            if (first) vr_str_drop(first);
            first = dispatch_error("event feedback exceeds 10000 queued deliveries");
            while (dispatch_head) {
                Dispatch *job = dispatch_head;
                dispatch_head = job->next;
                release_dispatch(job);
            }
            dispatch_tail = NULL;
            break;
        }
        Dispatch *job = dispatch_head;
        dispatch_head = job->next;
        if (!dispatch_head) dispatch_tail = NULL;
        context = job->bindings;
        void *error = job->callback(job->work);
        if (context != job->bindings) vr_fail(19);
        context = dispatch_origin;
        if (error) {
            if (!first) first = error;
            else vr_str_drop(error);
        }
        release_dispatch(job);
    }
    dispatch_origin = NULL;
    dispatch_running = 0;
    return first;
}

Array *vr_arr_clone_in(const Array *source, ValueContext *context) {
    if (!source) return NULL;
    Array *copy = vr_arr_new(source->clone ? NULL : source->data, source->len,
                             source->width, source->clone, source->drop);
    if (source->len && source->clone)
        walk_clone((ValueJob){source, copy, NULL, 0}, context);
    return copy;
}
Array *vr_arr_clone(const Array *source) { return vr_arr_clone_in(source, NULL); }

void vr_arr_drop_in(Array *array, ValueContext *context) {
    if (!array) return;
    if (!array->len || !array->drop) {
        release_array(array);
        return;
    }
    walk_drop((uintptr_t)array, context);
}
void vr_arr_drop(Array *array) { vr_arr_drop_in(array, NULL); }

void vr_arr_swap(Array *array, int32_t a, int32_t b) {
    if (a < 0 || b < 0 || (uint32_t)a >= array->len || (uint32_t)b >= array->len) vr_fail(3);
    const size_t width = array->width;
    unsigned char *left = array->data + (size_t)a * width;
    unsigned char *right = array->data + (size_t)b * width;
    for (size_t i = 0; i < width; i++) {
        const unsigned char slot = left[i];
        left[i] = right[i];
        right[i] = slot;
    }
}
void vr_arr_append_all(Array *array, Array *insert) {
    if (array == insert || array->width != insert->width || insert->len > INT32_MAX - array->len) vr_fail(4);
    const size_t next = array->len + insert->len;
    vr_arr_reserve(array, (int32_t)next);
    __builtin_memcpy(array->data + array->len * array->width, insert->data, insert->len * insert->width);
    array->len = next;
    free(insert->data);
    free(insert);
}
void vr_arr_remove(void *output, Array *array, int32_t index) {
    if (index < 0 || (uint32_t)index >= array->len) vr_fail(3);
    const size_t width = array->width;
    unsigned char *slot = array->data + (size_t)index * width;
    __builtin_memcpy(output, slot, width);
    --array->len;
    __builtin_memmove(slot, slot + width, (array->len - (uint32_t)index) * width);
    __builtin_memset(array->data + array->len * width, 0, width);
}
Array *vr_arr_splice(Array *array, int32_t start, int32_t count, Array *insert) {
    if (array == insert || array->width != insert->width) vr_fail(3);
    const size_t width = array->width;
    const size_t len = array->len;
    int64_t offset = start < 0 ? (int64_t)len + start : start;
    size_t at = offset < 0 ? 0 : (size_t)offset;
    if (at > len) at = len;
    size_t removed = count < 0 ? 0 : (size_t)count;
    if (removed > len - at) removed = len - at;
    if (insert->len > INT32_MAX - (len - removed)) vr_fail(4);
    size_t next = len - removed + insert->len;
    Array *result = vr_arr_new(array->data + at * width, removed, width, array->clone, array->drop);
    vr_arr_reserve(array, (int32_t)next);
    __builtin_memmove(array->data + (at + insert->len) * width, array->data + (at + removed) * width,
                      (len - at - removed) * width);
    __builtin_memcpy(array->data + at * width, insert->data, insert->len * width);
    if (next < len) __builtin_memset(array->data + next * width, 0, (len - next) * width);
    array->len = next;
    free(insert->data);
    free(insert);
    return result;
}

/* Explicit ExecutionContext snapshots have the same binding layout as the
 * compiler's {u64, Shared<_ExecutionCell>} record. Transfer captured cells
 * into the owned array, then clone on each independent activation. */
typedef struct { uint64_t id; Shared *cell; } Binding;
typedef struct { Frame *previous, *frames; } Execution;
_Static_assert(sizeof(Binding) == 16 && offsetof(Binding, cell) == 8, "execution binding");
_Static_assert(sizeof(Execution) <= 24, "execution scratch slot");
Array *vr_execution_capture(Clone clone, Drop drop) {
    if (!clone || !drop) vr_fail(14);
    Frame *snapshot = capture();
    size_t length = 0;
    for (Frame *frame = snapshot; frame; frame = frame->previous) length++;
    Array *array = vr_arr_new(NULL, length, sizeof(Binding), clone, drop);
    Binding *out = (Binding *)array->data;
    while (snapshot) {
        Frame *frame = snapshot;
        snapshot = frame->previous;
        *out++ = (Binding){frame->id, frame->cell};
        free(frame);
    }
    return array;
}
void vr_execution_enter(Execution *activation, const Array *snapshot) {
    if (!activation || !snapshot || snapshot->width != sizeof(Binding)) vr_fail(14);
    if (!vr_execution_can_run()) vr_fail(18);
    const Binding *values = (const Binding *)snapshot->data;
    activation->previous = context;
    activation->frames = NULL;
    Frame **tail = &activation->frames;
    for (size_t i = 0; i < snapshot->len; i++) {
        if (!values[i].id || (values[i].id & LOCAL)) vr_fail(14);
        *tail = allocate(1, sizeof(Frame));
        (*tail)->id = values[i].id;
        (*tail)->cell = vr_shared_clone(values[i].cell);
        tail = &(*tail)->previous;
    }
    context = activation->frames;
}
void vr_execution_leave(Execution *activation) {
    if (!activation || context != activation->frames) vr_fail(14);
    context = activation->previous;
    release_bindings(activation->frames);
    *activation = (Execution){0};
}

/* A WIT call owns all tasks created after its mark. No coroutine frame may
 * outlive the handles or canonical memory lent to that invocation. */
uint64_t vr_task_mark(void) {
    if (current || running || constructing || draining) vr_fail(15);
    return next_id;
}
void vr_task_finish(uint64_t mark) {
    if (!mark || mark > next_id || current || running || constructing || draining) vr_fail(15);
    while (tasks && tasks->id >= mark) {
        if (!vr_task_cancel(tasks->id)) vr_fail(15);
    }
}

/* A WASI command owns the instance. A freestanding host can request the same
 * boundary explicitly, after its last call and before releasing the instance.
 * Never tear down defaults on a per-call WIT task finish. */
void vr_task_shutdown(void) {
    if (defaults_closing || context || dispatch_running) vr_fail(14);
    vr_task_finish(1);
    if (observer.type) release_callback(&observer);
    if (context || defaults_closing) vr_fail(14);
    defaults_closing = 1;
    for (Default *entry = defaults; entry; entry = entry->next) {
        if (entry->closing) vr_fail(14);
        entry->cleanup.value.code.finish(entry->cleanup.value.environment);
        if (context) vr_fail(14);
    }
    while (defaults) {
        Default *entry = defaults;
        defaults = entry->next;
        release_callback(&entry->cleanup);
        vr_shared_drop(entry->frame.cell);
        free(entry);
    }
#ifdef TEYRA_WASM_CHECK_ALLOCATIONS
    vr_test_memory_finish();
#endif
}

#ifdef __wasi__
void vr_runtime_end(void) { vr_task_shutdown(); }
#endif
