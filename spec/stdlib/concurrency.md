# Snapshot-isolated tasks and bounded channels

These signatures describe the 0.6 native runtime contract for compiler integration.

## Signatures

```pino
channel[T](capacity int) Channel[T]
Channel[T]:send(value T) bool
Channel[T]:recv() Option[T]
Channel[T]:close() void
spawn fn { ... } Task[T]
Task[T]:join() T
```

## Rules

- CONC-1: `spawn fn { ... }` is recognized contextually immediately before `fn {` and desugars to a zero-parameter block lambda returning a concrete non-void type `T`, while ordinary lambdas still require parentheses (`FN-9`, `FN-10`, `TYPE-17`). [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-2: Tasks run on dedicated OS threads with isolated heaps and thread-local allocators so ordinary local Perceus RC, slab allocation, and copy-on-write uniqueness checks remain non-atomic. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-3: Effect-only tasks return a boolean acknowledgment; detached tasks, nested `spawn`, task value transfer, and task schedulers are not part of 0.6. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-4: Every spawned task must be bound as `val t = spawn fn { ... }` and consumed by one explicit `t:join()` in the same lexical block along every normal path, releasing the thread handle and result packet without a blocking destructor. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-5: A task may capture only immutable outer bindings (local mutation inside the worker is permitted) and direct `Channel[T]` handles; nested `Channel[T]` values inside captured structs, collections, messages, or task results are forbidden. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-6: Task captures, channel messages, and task results are restricted to the structural snapshot transfer whitelist: scalars (including [fixed-width numbers](../features/numeric.md), NUM-14), enums, strings, tuples, structs, unions, vectors, maps, and sets composed recursively from transferable types (memoized for recursive types). [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-7: Snapshot packing copies active fields, visible string bytes, live entries in order, and observable collection capacities via an iterative worklist with object-to-index memoization so shared DAGs remain shared locally after reconstruction, using process `malloc`/`free` storage outside slabs. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-8: The compiler checks nested captures and direct callees transitively after generic substitution (including imported functions and recursive SCCs, before inlining hides edges), permitting pure operations, task-local data operations, channel operations, and panic. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-9: `channel[T](capacity)` creates a bounded FIFO channel for transferable type `T`; `send` packs before locking, transfers packet ownership on enqueue, and returns `true`, or frees the packet and returns `false` if closed. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-10: `recv` detaches a queued packet under lock and unpacks outside the lock, draining all queued items before returning `Option::None` after close. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-11: `close` is idempotent and wakes both waiting senders and waiting receivers. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-12: Each local channel wrapper holds one synchronized control pin, waiting tasks retain pins through each wait, and the last pin discards queued packets, destroys wait objects, and frees the control with no fairness guarantee. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-13: `PINO_THREADS` is emitted only for programs that use tasks or channels and is passed consistently to every runtime translation unit, leaving non-threaded builds with zero added TLS lookups, branches, or atomics. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]

## Errors

- CONC-E1: A non-positive channel capacity or a capacity that overflows checked allocation panics with `"Channel capacity must be positive and fit in memory."`. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E2: Operating system thread creation failure releases the task packet and panics with `"Could not start a task."`. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E3: Copying, storing, passing, capturing, returning, escaping, carrying across a backedge, leaving unjoined across a `?` early return, or double-joining a task is rejected with `"Join task 't' exactly once before leaving this block."`. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E4: Capturing an outer `var`, `val mut`, `mut` parameter/receiver, alias, or captured cell (even read-only) is rejected with `"Task cannot capture mutable 'x'. Copy it into a val first."`. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E5: Accessing globals (including RC-backed `val` globals), unresolved indirect or interface calls, network calls, process exit, or host effects inside a task body or its transitive direct callees is rejected at compile time. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E6: Transferring functions, interfaces, regexes, pools, handles, sockets, task values, internal pointers, or non-direct `Channel[T]` values across a task or channel boundary is rejected at compile time. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E7: Worker panics follow `ERR-3`/`ERR-4`/`ERR-5`, reporting the worker's frames and terminating the run with exit code `101` (fatal `_exit` in C; first panic recorded, peers cancelled, waits woken, and workers reaped in the VM). [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]
- CONC-E8: Sandboxed hosts (playground, WASM, and other disabled hosts) reject task and channel operations before blocking or creating threads with `"Concurrency is disabled on this host."`. [src: spec/decisions/D-198-snapshot-tasks-and-bounded-channels.md, runtime-re/pino_threads.h, ticket 170] [no-case: native runtime contract pending compiler integration in ticket 174]

## Native bindings

The C99 runtime contract is declared in [`runtime-re/pino_threads.h`](../../runtime-re/pino_threads.h) and guarded by `#ifdef PINO_THREADS` (link with `-pthread` on POSIX and define `PINO_THREADS` consistently across the program and every runtime translation unit).

- Tasks: `pino_task_spawn`, `pino_task_join` (with `pino_task_retain` and `pino_task_release` for handle ownership).
- Channels: `pino_chan_new`, `pino_chan_send`, `pino_chan_recv`, `pino_chan_close` (with `pino_chan_retain` and `pino_chan_release` for control pin ownership).
- String packets: `pino_pack_string`, `pino_unpack_string`, and `pino_drop_string_packet` copy only visible bytes via `pino_packet_alloc`/`pino_packet_free` outside local slabs.
- Thread bootstrap: `pino_thread_run` initializes per-worker TLS state and merges `PinoThreadCounts` back on join.
