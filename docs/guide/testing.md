# Testing in Pino

Pino has built-in `test` blocks and a test runner, `pino test`. You don't need an external library or special assertion functions.

## Writing a test

Save this example as `math_test.pino`. Give each top-level `test` block a descriptive name and use `assert(...)` to check a condition.

<!-- check: ok test -->
```pino
fn add(a int, b int) int {
  return a + b
}

test "adds two numbers" {
  assert(add(2, 3) == 5)
}
```

Run tests from your project folder:

```bash
pino test
```

You can also pass a single file or a folder:

```bash
pino test math_test.pino
pino test test
```

## How Pino finds tests

With no path, `pino test` searches the current folder recursively (skipping `bin/`, `obj/`, `tooling/` and `.git/`) and runs:

- every file named `*_test.pino`,
- every `.pino` file inside any `test/` folder, and
- any other `.pino` file that contains at least one `test` block.

`pino run` and `pino build` ignore `test` blocks, so you can keep small tests right beside the functions they check or place them in `test/`.

## Assertions

Try changing `return a + b` in `math_test.pino` to `return a + b + 1` and run `pino test math_test.pino` again. The failure shows the comparison and the value of each side that isn’t a literal.

```text
  [FAIL] adds two numbers  (math_test.pino:6)
         `add(2, 3) == 5` was false.
         add(2, 3) is 6
```

Change the function back to `return a + b` to make the test pass.

Strings are shown in quotes so whitespace and empty strings are easy to spot. You can also pass an optional message as a second argument:

<!-- check: ok test -->
```pino
test "worker is ready" {
  val status = "ready"
  assert(status == "ready", "worker must finish first")
}
```

Each side of a comparison is evaluated once, so expressions with side effects behave the same way inside `assert` as outside it.

## Isolation between tests

`pino test` starts each `test` block in a fresh program state (TEST-4). It initializes imported modules and runs the file’s top-level code before each test, skipping `fn main`. All callers within one test see the same module state. Changes never carry over to the next test.

<!-- check: ok test -->
```pino
var count = 0

test "first test changes count" {
  count = 99
  assert(count == 99)
}

test "second test starts fresh" {
  assert(count == 0)
}
```

In a file with `fn main`, top-level `val` bindings are initialized before each test and `fn main` is skipped:

<!-- check: ok test -->
```pino
val greeting = "hello"

fn main {
  println("not called by pino test")
}

test "uses top-level val without running main" {
  assert(greeting == "hello")
}
```

If an `assert` fails or a test panics, that test stops immediately and the remaining tests still run. Anything printed with `println` is hidden for passing tests and shown indented under `[FAIL]` for failing tests.

## Testing module internals with `@@Testable`

A module can mark helper functions `@@Testable` instead of `pub`. Files named `*_test.pino` or placed under `test/` can import them. Regular code cannot. See the [Pricing module example](patterns.md#6-keep-modules-small-with-pub-and-testable).

## Memory leak warnings and `--strict`

After each passing test finishes, Pino checks whether any heap-allocated objects are still alive (for example, a closure capturing a `var` in a reference cycle). By default, leaks are printed as a `warning:` list under `[PASS]` and the test still passes:

```text
  [PASS] build cache
         warning: 2 objects were still alive when this test ended:
           - captured variable (fn () -> int)
           - closure
```

Pass `--strict` to turn any leak into a test failure (`[FAIL]` with `error:` and exit code `1`):

```bash
pino test --strict
```

## Runner options

| Option | What it does |
| :--- | :--- |
| `--vm` | Run with Pino's built-in runner (the default). |
| `--c` | Compile to a native program with leak checking enabled, then run each test in a fresh process. |
| `--json` | Write test results as a single JSON object. |
| `--strict` | Treat memory leaks as test failures. |
| `--filter <text>` | Run only tests whose name contains `<text>` (case-insensitive). |

Prev: [Things that surprise newcomers](surprises.md) · Next: [Idiomatic patterns](patterns.md).
