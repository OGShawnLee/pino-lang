# Making decisions

So far, every program we wrote followed a straight path from the first line to the last. Real programs need to look at a situation and choose what to do next, like deciding whether to carry an umbrella or greet someone by name.

## Choosing with `if` and `else`

The keyword `if` asks a yes-or-no question. If the answer is `true`, Pino runs the lines inside the curly braces. You can optionally add `else` to say what should happen when the answer is `false`.

<!-- check: ok -->
```pino
val raining = true
if raining {
  println("Bring an umbrella.")
} else {
  println("Sunglasses are fine.")
}
```

When you have more than two possibilities, chain another question with `else if`. Pino checks each condition from top to bottom and stops at the very first one that is `true`.

<!-- check: ok -->
```pino
val temp = 18
if temp >= 25 {
  println("Warm day.")
} else if temp >= 15 {
  println("Mild day.")
} else {
  println("Chilly day.")
}
```

## Asking questions with comparisons

To build a yes-or-no question, compare two values. Remember that a single `=` gives a variable a value, while a double `==` checks whether two values are equal.

| Comparison | Meaning |
| :--- | :--- |
| `==` | Equal to |
| `!=` | Not equal to |
| `<` | Less than |
| `<=` | Less than or equal to |
| `>` | Greater than |
| `>=` | Greater than or equal to |

Comparisons work on numbers and also on text. Here is a quick check comparing two grocery totals and a coupon code.

<!-- check: ok -->
```pino
val total = 48
val code = "FRESH"
println(total > 30)        # true
println(code == "FRESH")   # true
println(code != "SUMMER")  # true
```

## Combining questions with `and`, `or`, and `not`

Sometimes one question is not enough. Pino spells logic with plain English words instead of punctuation symbols, so conditions read almost like a sentence.

<!-- check: ok -->
```pino
val has_ticket = true
val door_open = true
val vip = false

if (has_ticket and door_open) or vip {
  println("Come on in.")
} else {
  println("Please wait outside.")
}
```

`and` is true only when both sides are true. `or` is true when at least one side is true. `not` flips a true value to false and a false value to true.

<!-- check: ok -->
```pino
val busy = false
if not busy {
  println("Time for a short walk.")
}
```

## Picking a value directly

When all you want is to choose between two values, Pino lets you write `if` right inside an assignment. In this short form, use `then` before the first choice and always include `else`.

<!-- check: ok -->
```pino
val items = 1
val label = if items == 1 then "item" else "items"
println("You have $items $label.")
```

This keeps small wording choices compact and easy to read without repeating the variable name twice.

## Why Pino insists on real yes-or-no questions

Some languages quietly treat the number `0` as false and any other number as true. Pino does not. Every `if` condition must be a real `bool`, so you always say exactly what you mean.

<!-- check: PN3112 -->
```pino
val items_left = 0
if items_left {
  println("Still some left.")
}
```

Instead, write `if items_left > 0` or `if items_left != 0`. It takes two extra characters and saves you from guessing later.

Next: [Loops and lists](loops-and-lists.md).
