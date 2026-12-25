# Idiomatic patterns in Pino

This page collects the patterns that work with Pino 0.5's value semantics, mutability rules, error handling, and tooling instead of fighting them.

Short snippets are designed to run inside a file or script; multi-file examples show each file's module header. Every snippet follows the Pino 0.5 specification in [`spec/SPEC.md`](../../spec/SPEC.md).

## 1. Protect invariants with private fields and `static fn new`

In Pino, struct fields are **private to their module by default** (`D-163`). Use that split intentionally:

- **Plain data (DTOs, configs, geometry):** mark fields `pub` (or `pub mut`) so callers can build and read them directly with struct literals.
- **Types with invariants (balances, non-empty names, valid ranges):** leave the fields private and expose a `static fn new(...) Result[T, string]` constructor (or a `pub fn`) that checks the rules before returning an instance.

```pino
module Bank

pub struct Account {
  pub owner string
  mut balance int

  static fn new(owner string, initial int) Result[Account, string] {
    if owner:trim() == "" {
      return Result::Failure("owner name must not be empty")
    }
    if initial < 0 {
      return Result::Failure("initial balance must not be negative")
    }
    return Result::Success(Account { owner, balance: initial })
  }

  mut fn deposit(amount int) Result[void, string] {
    if amount <= 0 {
      return Result::Failure("deposit must be positive")
    }
    balance += amount
    return Result::Success
  }

  fn get_balance() int {
    return balance
  }
}
```

Outside `Bank`, callers can't construct an `Account` with a negative balance or overwrite `balance` directly (`STRUCT-E13`):

```pino
from Bank import Account

fn main() Result[void, string] {
  var acct = Account::new("Ada", 100)?
  acct:deposit(25)?
  println(acct:owner, acct:get_balance())   # Ada 125
  return Result::Success
}
```

When a struct has no invariants to guard, keep it simple with `pub` fields:

```pino
pub struct Point {
  pub mut x float
  pub mut y float
}
```

*Spec: STRUCT-2, STRUCT-11, STRUCT-15, STRUCT-20, STRUCT-E13, D-163, D-179.*

## 2. Mutate in place without hidden copies

Pino uses **copy-on-write (CoW)** backed by Perceus reference counting. When a vector, map, set, or pool has only one live owner, mutating it happens **in place** with zero copying. A copy only happens if you mutate a value while another live binding still holds it.

Three habits keep hot paths allocation-free:

- Use **`val mut`** for a collection or struct you populate in place but never replace with a new value.
- Use **`mut` parameters** (`fn f(mut items []int)`) and call-site **`mut`** (`f(mut buf)`) so functions update your buffer directly instead of returning a copy.
- Avoid keeping an extra snapshot variable alive across a mutation unless you actually want a snapshot.

```pino
fn append_squares(mut out []int, count int) {
  for i in count {
    out:push(i * i)
  }
}

fn main() {
  val mut buf = []int
  append_squares(mut buf, 5)
  println(buf)   # [0, 1, 4, 9, 16]
}
```

At a call site, Pino enforces **exclusivity**: you can't pass the same variable twice as `mut` in one call (for example, `swap(mut x, mut x)` is rejected with `PN3226`). That guarantee is what makes in-place mutation predictable and safe to optimize.

Inside structs, pair `mut` fields with `mut fn` methods when you want in-place updates:

```pino
struct Stats {
  mut total int
  mut count int

  mut fn record(value int) {
    total += value
    count += 1
  }
}
```

See [Values, not objects](values-and-mutation.md) for the full breakdown of `val`, `val mut`, `var`, and `mut`.

*Spec: VAR-12, FN-1, FN-E14 to FN-E16, D-177, D-179, D-180, D-183.*

## 3. Handle errors with `Result`, `Option`, `?`, and `or { ... }`

Pino has no exceptions. Use:

- **`Option[T]`** (`Option::Some(v)` / `Option::None`) when a missing value is normal.
- **`Result[T, E]`** (`Result::Success(v)` / `Result::Failure(e)`) when the caller needs to know *why* something failed.
- **`?`** to propagate failures up to the enclosing function.
- **`or { ... }`** to recover locally (inside the block, `err` holds the failure value, or `"None"` for `Option::None`).
- **`panic(message)`** only for unrecoverable bugs—never for invalid user input.

### Parsing and recovering without panicking

```pino
fn parse_port(raw string) Result[int, string] {
  val n = int(raw:trim()) or {
    return Result::Failure("not a valid port number: $raw")
  }
  if n < 1 or n > 65535 {
    return Result::Failure("port out of range: $n")
  }
  return Result::Success(n)
}

fn load_port(raw string) int {
  return parse_port(raw) or {
    println("Warning: $err; using 8080")
    yield 8080
  }
}
```

When you want to handle both outcomes explicitly, `match` expressions use `->` for single-expression arms:

```pino
fn describe_port(res Result[int, string]) string {
  return match res {
    when Result::Success(p) -> "listening on :$p"
    when Result::Failure(e) -> "invalid config: $e"
  }
}
```

### Returning `Result` from `main`

For CLI tools, let `main` return `Result[void, string]` so you can use `?` directly. If `main` returns `Result::Failure(e)`, Pino prints `Error: <e>` to `stderr` and exits with code `1`. For `Result[void, E]`, write the success value as bare `Result::Success` (no parentheses).

```pino
fn main() Result[void, string] {
  val port = parse_port("8080")?
  println("Ready on port $port")
  return Result::Success
}
```

*Spec: ERR-1 to ERR-19, ERR-22 to ERR-24, MATCH-7, D-080, D-140, D-162.*

## 4. Model linked and graph data with `Pool[T]` and `Handle[T]`

Because values copy on assignment, storing one struct directly inside another won't give you a shared reference. Instead of object webs or reference cycles, keep entities in a **`Pool[T]`** and link them with **`Handle[T]`**.

A `Handle[T]` stores a slot index plus a generation counter:

- Removing an element increments its slot's generation, so stale handles are **caught instead of silently aliasing a reused slot**.
- Optional links use `Option[Handle[T]]`; lists of neighbors use `[]Handle[T]`.
- There are no reference cycles and no GC pauses.

```pino
struct Node {
  pub label string
  pub mut next Option[Handle[Node]]
}

fn main() {
  var nodes = Pool[Node]
  val a = nodes:add(Node { label: "start", next: Option::None })
  val b = nodes:add(Node { label: "end", next: Option::None })
  nodes[a]:next = Option::Some(b)

  val first_next = nodes[a]:next or {
    yield b
  }
  println(nodes[first_next]:label)   # end

  # Remove safely and handle stale references without panicking:
  nodes:remove(b)
  val still_there = nodes:get(b)
  match still_there {
    when Option::Some(n) {
      println(n:label)
    }
    when Option::None {
      println("node was removed")
    }
  }
}
```

Check liveness with `h in nodes` or `nodes:get(h)` when a handle might be stale; indexing `nodes[h]` directly panics if `h` has been removed. See [`spec/features/pools.md`](../../spec/features/pools.md) and [`spec/stdlib/pool.md`](../../spec/stdlib/pool.md) for full details.

*Spec: POOL-1 to POOL-14, POOLLIB-1 to POOLLIB-8, D-185.*

## 5. Scan fast at the byte level with `byte`, `[]byte`, `byte_len`, and `byte_at`

Pino strings are UTF-8:

- `s:len` counts Unicode code points (**runes**), and `for ch in s` iterates runes.
- `s:byte_len` returns the UTF-8 byte count in **O(1)**.
- `s:byte_at(i)` reads the `byte` at UTF-8 offset `i` in **O(1)**.
- `s:bytes()` returns an independent `[]byte` copy of the raw UTF-8 bytes.

Reach for **runes** when you're working with user-visible text. Reach for **bytes** when you're writing ASCII parsers, lexers, protocol decoders, or checksum loops where O(1) indexing matters.

```pino
fn count_newlines(input string) int {
  val nl = byte('\n')
  var lines = 0
  for i in input:byte_len {
    if input:byte_at(i) == nl {
      lines += 1
    }
  }
  return lines
}

fn is_ascii_digit(b byte) bool {
  return b >= byte('0') and b <= byte('9')
}

fn main() {
  val sample = "alpha\nbeta\ngamma\n"
  println(count_newlines(sample))        # 3
  println(is_ascii_digit(byte('7')))     # true
  println(int(sample:byte_at(0)))        # 97 ('a')
}
```

`byte` is an unsigned 8-bit integer (`0..255`). Comparisons (`==`, `<`, `>=`) work directly between two bytes, while arithmetic wraps modulo 256. Convert explicitly with `byte(x)`, `int(b)`, `rune(b)`, or `str(b)`.

*Spec: STRLIB-1, STRLIB-20 to STRLIB-22, BUILTIN-22, D-192.*

## 6. Keep modules small with `pub` and `@@Testable`

Expose only the functions and types other modules actually need with `pub`. When you want to unit-test an internal helper without making it part of your public API, mark it **`@@Testable`**:

- Files named `*_test.pino` or placed under `test/` can import `@@Testable` declarations.
- Regular production files cannot import them (`MOD-E8`).
- `pub` and `@@Testable` are mutually exclusive (`MOD-E5`), and neither can be placed on a top-level `var` or `val mut` (`MOD-E9`).

```pino
module Pricing

@@Testable fn clamp_discount(pct int) int {
  if pct < 0 {
    return 0
  }
  if pct > 50 {
    return 50
  }
  return pct
}

pub fn apply_discount(price int, pct int) int {
  val safe = clamp_discount(pct)
  return price - (price * safe) / 100
}
```

```pino
# test/pricing_test.pino
from Pricing import clamp_discount, apply_discount

test "clamps out-of-range discounts" {
  assert(clamp_discount(-10) == 0)
  assert(clamp_discount(80) == 50)
}

test "applies capped discount" {
  assert(apply_discount(200, 80) == 100)
}
```

Run tests with leak checking turned into a hard failure:

```bash
pino test --strict
```

See [Testing](testing.md) for more on `test` blocks, `assert`, and `--c`.

*Spec: MOD-5, MOD-8, MOD-E5, MOD-E8, MOD-E9, D-064, D-163.*

## 7. Performance and tooling tips for Pino 0.5

A quick reference for getting the most out of the 0.5 toolchain:

- **Choose an optimization tier** for native builds with `--opt low|medium|high` (`low` is the default for fast iteration; `medium` balances compile time and speed; `high` / `--release` optimizes aggressively):
  ```bash
  pino run --c --opt high main.pino
  pino build --release main.pino
  ```
- **Check memory behavior** while developing:
  ```bash
  pino run --c --check-memory main.pino
  pino run --c --stats main.pino
  ```
  `--check-memory` catches leaks (and use-after-free on `pino build`); `--stats` prints memory operation counts to `stderr`.
- **Inspect optimizer passes** with `pino ir` when you want to verify in-place reuse, borrow inference, or bounds-check elimination:
  ```bash
  pino ir --pass reuse --fn append_squares main.pino
  pino ir --pass bce --fn count_newlines main.pino
  ```
  Supported passes: `pre-rc`, `inline`, `rc`, `moves`, `reuse`, `borrows`, `fusion`, `drop-spec`, `uniqueness`, `bce`, and `all`.
- **Editor support (`pino lsp`)**: run the built-in Language Server Protocol server over stdio in Zed or VS Code for live diagnostics and navigation.
- **AI agent tooling (`pino mcp`)**: run the built-in Model Context Protocol server over stdio (`pino_check`, `pino_run`, `pino_ir`, `pino_explain`, `pino_spec_lookup`).

---

Back to [Pino guide](README.md).
