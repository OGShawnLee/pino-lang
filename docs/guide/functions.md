# Functions

When a piece of work shows up more than once, or when a file starts feeling long, give that task its own name. A function wraps a few lines together so you can read the big picture at a glance and reuse the same logic safely.

## Writing a simple function

Use `fn`, a clear name, parentheses for any inputs, and curly braces for the steps inside. Here is a small function that prints a friendly greeting for anyone.

<!-- check: ok -->
```pino
fn greet(name string) {
  println("Hello, $name! Welcome back.")
}

fn main() {
  greet("Elena")
  greet("Tom")
}
```

In `fn greet(name string)`, `name` is the input the caller passes in, and `string` tells Pino what kind of value it expects. When `main` runs `greet("Elena")`, Pino jumps into `greet`, sets `name` to `"Elena"`, prints the line, and comes right back to `main`.

## Sending a value back with `return`

Printing is helpful for showing something to a person, though often you want a function to compute an answer and hand it back so the rest of your program can use it. Write the type of the answer after the closing parenthesis and use `return`.

<!-- check: ok -->
```pino
fn total_with_tip(bill float, tip_percent float) float {
  val tip = bill * (tip_percent / 100)
  return bill + tip
}

fn main() {
  val final_price = total_with_tip(40.0, 15.0)
  println("Total to pay: $final_price")
}
```

Inside `total_with_tip`, `bill` and `tip_percent` are inputs, and the `float` right before `{` promises that the function hands back a decimal number. Once `return` runs, the function finishes immediately and hands that result to `final_price`.

If you prefer, you may leave off the return type on a simple function and let Pino figure it out from your `return` lines. Writing it down explicitly is still a nice habit for longer functions because readers see what comes back without reading the body.

## A function with several small helpers

Good functions stay short and focused on one clear job. Suppose we want to format a short weather summary from a temperature in Celsius.

<!-- check: ok -->
```pino
fn c_to_f(celsius float) float {
  return (celsius * 9 / 5) + 32
}

fn mood(celsius float) string {
  if celsius >= 24 {
    return "warm"
  }
  if celsius >= 14 {
    return "mild"
  }
  return "cool"
}

fn main() {
  val today = 20.0
  println("Today is $(mood(today)): $today C ($(c_to_f(today)) F)")
}
```

Notice how `main` reads almost like plain English. Each helper answers one small question, and you can test or change one without untangling the other.

## Two helpful rules to know

In Pino, every function in the same file has its own unique name. You cannot declare two functions both named `show` with different input types, and there are no hidden default argument values. If you want a common default, write a second short function that calls the first one with that value.

<!-- check: ok -->
```pino
fn make_tea(kind string, spoons_sugar int) string {
  return "$kind tea with $spoons_sugar sugar"
}

fn plain_tea(kind string) string {
  return make_tea(kind, 0)
}

println(plain_tea("green"))
println(make_tea("black", 2))
```

It also helps to know that function bodies always use curly braces `{ ... }`. There is a shorter arrow form `fn (x) -> x * 2` for tiny unnamed functions, called lambdas, that you pass directly into another call such as filtering a list.

<!-- check: ok -->
```pino
val prices = [3, 12, 8, 25, 6]
val under_ten = prices:filter(fn (price) -> price < 10)
println(under_ten)  # [3, 8, 6]
```

You will see `it` used as an even shorter way to write single-argument callbacks like `prices:filter(it < 10)`. Both mean the exact same thing, so pick whichever feels clearer to your eyes.

Next: [Structs and match](structs-and-match.md).
