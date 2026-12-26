# Getting started with Pino

Run your first Pino program, then keep score for a game. You’ll store scores, count points, choose a winner and handle invalid input.

## Run a first program

With `pino` installed, save this line in `main.pino`. The text after `#` is a comment showing the expected output.

<!-- check: ok -->
```pino
println("Hello, Pino!")   # Hello, Pino!
```

In a terminal, open the folder containing the file and run it.

```bash
pino run main.pino
```

This is **script mode**. Pino runs the statements in the file from top to bottom. Replace the file with this version to try **program mode**.

<!-- check: ok -->
```pino
fn main() {
  println("Hello, Pino!")   # Hello, Pino!
}
```

Pino calls `main` once automatically. Keep executable statements inside functions. The top level can hold imports, declarations and `val` constants.

Use `pino run main.pino` for either version. To compile a native executable, run `pino build main.pino`. Try each example below by replacing the contents of `main.pino` and running it again.

## Give values names

A **binding** gives a value a name. Start with `val` for a value that stays fixed. Use `var` when you need to change it. Pino infers the type from the initial value, or you can write the type after the name.

<!-- check: ok -->
```pino
val name string = "Ada"
var score = 8
score += 2
val bonus = 1.5
val won = score >= 10

println("$name scored $score")           # Ada scored 10
println("With bonus: $(score + bonus)")  # With bonus: 11.5
println(won)                             # true
```

Here `score` is an `int` (whole number), `bonus` is a `float` (floating-point number) and `won` is a `bool` (`true` or `false`). In a `string`, `$name` inserts a value and `$(expr)` inserts the result of an expression.

A `rune` is one Unicode code point, written in single quotes. A `byte` holds an integer from 0 to 255. The letter A has code point 65, which fits in one byte.

<!-- check: ok -->
```pino
val initial rune = 'A'
val code byte = byte(initial)
println(initial, code)   # A 65
```

## Write a function

In `fn name(parameter type) return_type { ... }`, each parameter names an input. Use `return` to send a value back. If you leave off the return type, Pino infers it from the `return` statements. Here both functions return an `int`.

<!-- check: ok -->
```pino
fn points(wins int) int {
  return wins * 3
}

fn total(wins int, draws int) {
  return points(wins) + draws
}

println(total(2, 1))   # 7
```

An ordinary parameter is read-only. To update the caller’s score, mark the parameter and the argument with `mut`.

<!-- check: ok -->
```pino
fn award(mut score int) {
  score += 3
}

var score = 4
award(mut score)
println(score)   # 7
```

[Values, not objects](values-and-mutation.md) explains when to use `val mut` and how Pino delays copying data until a change requires it (copy-on-write).

## Choose what to do

Use an `if` statement with braces to run code. Use `if condition then a else b` to choose a value.

<!-- check: ok -->
```pino
val score = 7
if score >= 5 {
  println("Qualified")   # Qualified
} else {
  println("Try again")
}
val prize = if score >= 10 then "gold" else "silver"
println(prize)   # silver
```

When there are several alternatives, `match` runs the first matching `when` branch. `else` handles the remaining cases.

<!-- check: ok -->
```pino
val place = 2
match place {
  when 1 { println("Gold") }
  when 2 { println("Silver") }   # Silver
  else { println("Finisher") }
}
```

## Repeat with `for`

A counted loop runs a fixed number of times, with `it` starting at zero. A condition loop runs while its condition is true. To visit each item in a collection, use `for x in items`.

<!-- check: ok -->
```pino
var score = 0
for 3 {
  score += it
}
println(score)   # 3

for score < 5 {
  score += 1
}
println(score)   # 5

val rounds = [3, 1, 3]
for points in rounds {
  score += points
}
println(score)   # 12
```

## Store scores in collections

A **vector** (`[]T`) keeps items of type `T` in order. For example, `[]int` creates an empty vector of integers. A **map** (`map[K, V]`) looks up a value by key. A **set** (`set[T]`) keeps each item once.

<!-- check: ok -->
```pino
var rounds = []int
rounds:push(3)
rounds:push(1)
println(rounds:len, rounds[0])   # 2 3

val scores = map[string, int] { "Ada" -> 7, "Bo" -> 4 }
if "Ada" in scores {
  println(scores["Ada"])   # 7
}

var winners = set[string] { "Ada" }
winners:add("Ada")
println("Ada" in winners, winners:len)   # true 1
```

Use `:push` to append, `:len` to count items and `in` to check membership. A colon selects a property like `:len` or a method like `:push(3)`. Vector indices start at zero. Check for a key before looking it up if it might be missing.

## Describe players and outcomes

A `struct` groups named fields. An `enum` gives you a fixed set of choices. Use `:` for a field on a value and `::` for a member of a type.

<!-- check: ok -->
```pino
enum Team { Red Blue }

struct Player {
  name string
  team Team
  score int
}

val ada = Player { name: "Ada", team: Team::Red, score: 7 }
println(ada:name, ada:team, ada:score)   # Ada Team::Red 7
```

A `union` lets each choice carry different data. A win needs a name and a draw needs none. Here `match` covers every possibility, so it needs no `else`.

<!-- check: ok -->
```pino
union Outcome { Win(string) Draw }

fn winner(a int, b int) Outcome {
  if a == b {
    return Outcome::Draw
  }
  return Outcome::Win(if a > b then "Ada" else "Bo")
}

match winner(7, 4) {
  when Outcome::Win(name) { println("$name wins") }   # Ada wins
  when Outcome::Draw { println("Draw") }
}
```

## Handle missing values and errors

Use `Option[T]` when a value might be absent. Popping a score removes it and returns `Option::Some(score)`. An empty vector gives `Option::None`. Use `or { yield ... }` to supply a fallback.

<!-- check: ok -->
```pino
var scores = [7]
val last Option[int] = scores:pop()
println(last or { yield 0 })           # 7
println(scores:pop() or { yield 0 })   # 0
```

Use `Result[T, E]` when you need a reason for failure. Converting text with `int(text)` returns either `Result::Success` with a number or `Result::Failure` with a message. The `?` unwraps success or returns the failure immediately from the enclosing function.

<!-- check: ok -->
```pino
fn add_bonus(text string) Result[int, string] {
  val score = int(text)?
  return Result::Success(score + 1)
}

println(add_bonus("7") or { yield 0 })     # 8
println(add_bonus("bad") or { yield 0 })   # 0
```

The invalid score skips the bonus. The caller chooses zero as the fallback.

## Read command-line arguments

`fn main` takes no parameters. The built-in `args()` returns a vector of strings (`[]string`) in order, excluding the program path. Try this with `pino run main.pino` first.

<!-- check: ok -->
```pino
fn main() {
  val names = args()
  val player = if names:len > 0 then names[0] else "Guest"
  println("Welcome, $player!")   # Welcome, Guest!
}
```

Now run `pino run main.pino -- Ada`. Everything after `--` goes to the program, so the greeting becomes `Welcome, Ada!`.

Next: [Values, not objects](values-and-mutation.md).
