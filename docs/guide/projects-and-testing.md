# Projects and testing

Once a program grows past a single page, splitting it into tidy files and checking your assumptions with automated tests makes everything calmer to maintain. This chapter covers modules, built-in tests, formatting, and multi-project workspaces.

## Splitting code into modules

A module is a file placed inside a `modules/` folder that begins with `module Name`. Only items marked `pub` are visible outside that file, so you can keep messy helpers private while exposing a clean front door.

Save the helper module in `modules/Greetings.pino`.

<!-- check: ok group=greetings file=modules/Greetings.pino -->
```pino
module Greetings

fn clean(name string) string {
  return name:trim()
}

pub fn hello(name string) string {
  val cleaned = clean(name)
  if cleaned == "" {
    return "Hello, friend!"
  }
  return "Hello, $cleaned!"
}
```

Now save your program in `main.pino` right beside the `modules/` folder.

<!-- check: ok group=greetings file=main.pino -->
```pino
import Greetings

fn main() {
  println(Greetings::hello("  Maya  "))
}
```

You can also write `from Greetings import hello` when you want to call `hello(...)` directly without repeating the module name. If a module grows large, Pino also supports placing several `.pino` files inside a folder such as `modules/Greetings/`.

## Writing tests right inside Pino

You do not need to install an extra test framework. Pino includes `test` blocks and `assert` right in the language. Place your tests in a file ending in `_test.pino` or inside a `test/` folder.

<!-- check: ok test -->
```pino
fn minutes_to_seconds(minutes int) int {
  return minutes * 60
}

test "converts minutes to seconds" {
  assert(minutes_to_seconds(2) == 120)
  assert(minutes_to_seconds(0) == 0)
}
```

Run your test suite from the terminal with `pino test`. To fail on memory leaks as well, add `--strict`.

```bash
pino test --strict
```

Each `test` block starts fresh with its own clean state, so one test can never accidentally spoil the next. When you run `pino run` or `pino build`, Pino skips `test` blocks automatically.

You can even pass an optional message to `assert` so a failure explains what you expected.

<!-- check: ok test -->
```pino
test "checks a non-empty title" {
  val title = "Notes"
  assert(title != "", "title should not be blank")
}
```

## Keeping style consistent with `pino fmt`

Arguing about spaces and line breaks is a waste of energy. Pino ships with a built-in formatter that tidies your files into one calm, predictable layout.

```bash
pino fmt
```

If you only want to verify that files are already formatted—for instance, in automated checks—pass `--check`.

```bash
pino fmt --check
```

## Organizing larger repositories with `pino.toml`

When you want to share one library across several small programs, add a `pino.toml` file at the root of your repository. This turns the folder into a workspace.

```toml
[workspace]
members = ["libs/shared", "apps/*"]
```

Inside a member folder such as `libs/shared`, you can optionally add a `pino.toml` naming the package and where its modules live.

```toml
[package]
name = "Shared"
modules = "src"
```

From any other member in the workspace, you can import its modules using the package name, such as `import Shared::Money`. Then check, test, or format every member together with one command.

```bash
pino check --workspace
pino test --workspace
pino fmt --workspace --check
```

Next: [Services and concurrency](services-and-concurrency.md).
