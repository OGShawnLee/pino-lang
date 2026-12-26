# D-198: Snapshot-isolated tasks and bounded FIFO channels

Status: accepted
Raised by: 134
Owner approval: 2026-12-25
Feature: spec/stdlib/builtins.md

## Question

How should Pino 0.6 support concurrent OS-thread tasks and channels without making ordinary local reference counting, copy-on-write uniqueness, or slab allocation pay atomic or TLS overhead?

## Decision

### Option A: Snapshot-isolated OS threads

Pino 0.6 adopts **snapshot-isolated value transfer** (Option A) between dedicated OS threads with isolated heaps and thread-local allocators. Ordinary local Perceus RC (`pino_rc_inc`/`pino_rc_dec`), slab allocation, and uniqueness checks stay non-atomic and unchanged. Only shared channel control blocks and task handoff packets are synchronized (using control-local mutexes and wait primitives).

### Language surface and lifetime

```text
channel[T](capacity int) -> Channel[T]
Channel[T]:send(v T) -> bool
Channel[T]:recv() -> Option[T]
Channel[T]:close() -> void
spawn fn { ... } -> Task[T]
Task[T]:join() -> T
```

- **Contextual `spawn`:** recognized immediately before `fn {` as a new expression, desugaring to a zero-parameter block lambda with inferred consistent value returns. Ordinary lambdas keep requiring parentheses (`FN-9`/`FN-10`).
- **Concrete non-void result:** `T` must be a concrete non-void type (`TYPE-17`); effect-only tasks return a boolean acknowledgment. No detach, nested `spawn`, task transfer, or scheduler in 0.6. Thread creation failure releases the packet and panics with `"Could not start a task."`.
- **Mandatory single lexical join:** require `val t = spawn fn { ... }` and exactly one explicit `t:join()` in the same lexical block along every normal path. Reject copying, storing, passing, capturing, returning, escaping, backedges carrying unjoined tasks, `?` early returns, and double joins with `"Join task 't' exactly once before leaving this block."`. Join releases the thread handle and result packet; there is no blocking destructor.

### Capture, effect, and structural transfer rules

- **Immutable captures only:** reject even read-only captures of outer `var`, `val mut`, `mut` parameters/receivers, aliases, and captured cells (e.g., `"Task cannot capture mutable 'x'. Copy it into a val first."`). Local mutation inside the worker is permitted.
- **Transitive pure-worker check:** validate nested captures and direct callees transitively after generic substitution (including imported functions and recursive SCCs, before inlining hides edges). Reject access to globals (even RC-backed `val` globals), unresolved indirect/interface calls, network calls, process exit, and host effects. Allow pure operations, task-local data operations, channel operations, and panic.
- **Structural snapshot transfer whitelist:** captures, channel messages, and task results may contain only scalars, enums, strings, tuples, structs, unions, vectors, maps, and sets built recursively from transferable components (memoized for recursive types). Reject functions, interfaces, regex, pools, handles, sockets, task values, and internal pointers.
- **Channel capture restriction:** a `Channel[T]` is allowed **only as a direct immutable capture** of a `spawn` block—never inside channel messages, task results, or nested fields of captured values—preventing `control -> packet -> control` cycles.
- **Snapshot packing:** iterative worklist copying active fields, string slice bytes, live entries in order, and observable collection capacities with object-to-index memoization so shared DAGs stay shared locally after reconstruction. Transport storage uses process `malloc`/`free` outside slabs (independent byte buffers in the VM).
- **Worker panics:** follow `ERR-3`/`ERR-4`/`ERR-5`, reporting the worker's frames and terminating the run with exit code `101`. C uses the fatal `_exit` path; the VM records the first panic, cancels peers, wakes waits, and reaps all workers before returning the panic.

### Bounded FIFO channels

- **Capacity:** must be positive and fit checked allocation; otherwise panic with `"Channel capacity must be positive and fit in memory."`.
- **Operations:** `send` packs before locking, transfers packet ownership on enqueue, and returns `true`, or frees the packet and returns `false` if closed. `recv` detaches under lock and unpacks outside, draining queued items before returning `Option::None`. `close` is idempotent and wakes both senders and receivers.
- **Control ownership:** each local wrapper holds one synchronized control pin. The last pin discards queued packets, destroys wait objects, and frees the control. Waiting tasks retain pins, so final drop cannot break protocol deadlocks. No fairness guarantee.

### Zero-overhead default builds and sandbox policy

- **Compiled out by default:** `PINO_THREADS` is emitted only for programs using tasks or channels and passed consistently to every runtime translation unit. Default non-threaded builds retain today's globals, slab fast path, frame macros, and positive local RC with **zero added TLS lookups, branches, or atomics**.
- **Sandboxed hosts:** Playground, WASM, and other disabled hosts reject task and channel operations before blocking or creating threads with `"Concurrency is disabled on this host."`.

## Rationale

Option A keeps the smallest proof surface and zero local RC cost while still enabling safe multi-threaded pipelines and shared DAG preservation. Deferring atomic RC promotion (Option B) or partial sharing (Option C) avoids complicating local uniqueness and slab reclamation until benchmarks justify them.
