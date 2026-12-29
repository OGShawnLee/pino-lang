# Missing values and errors

Programs deal with messy reality: a list might be empty, a user might type `"abc"` instead of `"12"`, or a file might not exist. Instead of surprising you with a hidden `null` or crashing out of nowhere, Pino puts those possibilities right in the open using `Option` and `Result`.

## When something might not be there: `Option`

Suppose you keep a list of waiting tasks and pull the last one off with `pop()`. If the list has something in it, you get a task back. If the list is empty, there is nothing to return.

Pino represents "either a value or nothing" with `Option[T]`. It is simply a built-in `union` with two cases: `Option::Some(value)` when something is there, and `Option::None` when nothing is there.

<!-- check: ok -->
```pino
var queue = ["Wash dishes"]
val first = queue:pop()
val second = queue:pop()

println(first)   # Option::Some("Wash dishes")
println(second)  # Option::None
```

Because `first` and `second` are ordinary `Option` values, you can handle both cases with `match`, or use the much shorter `or { yield ... }` form to pick a safe fallback right away.

<!-- check: ok -->
```pino
var queue = ["Reply to email"]
val next_task = queue:pop() or { yield "Take a break" }
val after_that = queue:pop() or { yield "Take a break" }

println(next_task)   # Reply to email
println(after_that)  # Take a break
```

If you ever want to declare a variable that starts empty and will be filled in later, use `var`, not `val`. Pino prevents you from locking an immutable `val` to a literal `Option::None`.

<!-- check: PN3206 -->
```pino
val nickname Option[string] = Option::None
```

## When something can fail: `Result`

Sometimes "nothing" is not enough information—you want to know why a step failed. When you convert text into a whole number with `int(text)`, Pino returns a `Result[int, string]`.

A `Result` has two cases: `Result::Success(value)` when everything worked, and `Result::Failure(reason)` when something went wrong. You can recover right on the spot using `or`, where `err` automatically holds the failure message.

<!-- check: ok -->
```pino
val parsed = int("42") or {
  println("Could not read number: $err")
  yield 0
}
val fallback = int("hello") or {
  println("Could not read number: $err")
  yield 0
}
println(parsed, fallback)
```

If your own function can fail, give it a `Result` return type. Here is a small helper that parses a kitchen timer setting and checks that it makes sense.

<!-- check: ok -->
```pino
fn parse_minutes(text string) Result[int, string] {
  val minutes = int(text:trim()) or {
    return Result::Failure("please enter a whole number")
  }
  if minutes <= 0 {
    return Result::Failure("minutes must be positive")
  }
  return Result::Success(minutes)
}

println(parse_minutes("10"))
println(parse_minutes("-2"))
```

## Passing failures along calmly with `?`

When a function calls several steps that can each fail, writing `or { return Result::Failure(err) }` over and over gets tiring. Placing `?` after a call says: "if this succeeded, give me the value; if it failed, return that failure immediately."

<!-- check: ok -->
```pino
fn add_two_inputs(a string, b string) Result[int, string] {
  val first = int(a)?
  val second = int(b)?
  return Result::Success(first + second)
}

println(add_two_inputs("7", "8"))
println(add_two_inputs("7", "oops"))
```

The `?` keeps the happy path straight and easy to read, while making every possible failure visible in the function's return type.

## Functions that succeed with no extra value

Sometimes a function only needs to report whether it worked, without handing back a number or text. Its return type is `Result[void, string]`. In that case, write bare `Result::Success` with no parentheses.

<!-- check: ok -->
```pino
fn check_age(age int) Result[void, string] {
  if age < 0 {
    return Result::Failure("age cannot be negative")
  }
  return Result::Success
}

println(check_age(20))
```

Leaving empty parentheses after `Result::Success` is caught clearly by the checker.

<!-- check: PN3313 -->
```pino
fn check_age(age int) Result[void, string] {
  return Result::Success()
}
```

## When to use `panic`

You will occasionally see `panic("reason")` in Pino code. Unlike `Result`, `panic` stops the whole program immediately. Save it for broken assumptions inside your own code that should never happen, and keep using `Result` for ordinary problems like invalid user input.

Next: [Values and mutation](values-and-mutation.md).
