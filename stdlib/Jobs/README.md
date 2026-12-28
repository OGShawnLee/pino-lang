# STD::Jobs

ProxyOne provides a bounded in-process job queue and a UTC cron calculator. Jobs, idempotency keys and dead letters live in memory for the lifetime of the queue.

## Drain a batch

```pino
from STD::Jobs import Job, JobQueue, RetryPolicy

struct Indexer {
  pub fn handle(job Job, attempt int) Result[void, string] {
    if job:name != "index" { return Result::Failure("Unknown job.") }
    if job:payload == "" { return Result::Failure("Missing document.") }
    val digest = sha256(job:payload:bytes())
    eprint_line_sync("$(job:id) attempt $attempt digest $digest")
    return Result::Success
  }
}

fn main {
  var queue = JobQueue::new(100, RetryPolicy {})
  queue:enqueue("index", "Hello", "doc-1"):unwrap()
  queue:run_workers(4, Indexer {}):unwrap()
  println(queue:stats():succeeded)
}
```

Use a positive capacity. `enqueue(name, payload, idempotency_key)` returns a job ID. A repeated nonempty key returns the existing ID even after completion or when the queue is full. Use an empty key to submit independent jobs. New work beyond capacity returns a failure.

`run_workers` accepts 1 to 128 workers and a value satisfying `JobHandler`. Each worker receives a copy of that value. Use worker-safe methods and transferable data. The caller owns the queue, submits one batch and waits for every worker to join. Completion order can differ from submission order.

Attempts start at 1. Defaults allow three attempts, with delays starting at 50 ms and doubling to a 5,000 ms cap. A retry sleeps on its worker. Handlers should tolerate repeated execution. A successful drain can include failed jobs. Inspect `dead_letters()` for the original job, total attempts and last error. After fixing the cause, `replay_dead_letter(id)` requeues the same job with a fresh attempt budget. A full queue leaves the dead letter intact.

`stats()` returns cumulative counts for `enqueued` (including replays), `succeeded`, `retried` and `dead_lettered`. Capacity limits pending jobs. Retained keys and dead letters have no automatic expiry.

## Calculate UTC run times

```pino
from STD::Jobs import parse_cron, next_run_ms, matches_utc

fn main {
  val schedule = parse_cron("*/15 9-17 * * 1-5"):unwrap()
  val next = next_run_ms(schedule, now_unix_ms()):unwrap()
  assert matches_utc(schedule, next)
  println(format_iso8601(next))
}
```

Fields are minute (0–59), hour (0–23), day of month (1–31), month (1–12) and weekday (0–6, with both 0 and 7 meaning Sunday). Use `*`, single values, inclusive ranges, lists, and steps such as `*/5` or `1-30/5`. When both day fields are restricted, either can match. If one begins with a wildcard, both must match.

`matches_utc` checks the containing minute. `next_run_ms` returns the first matching minute strictly after the timestamp, or a failure for an impossible or unrepresentable date. It searches at most one Gregorian cycle. The caller controls sleeping and enqueueing.

Run `pino test stdlib/Jobs/jobs_test.pino --check-memory --strict`.
