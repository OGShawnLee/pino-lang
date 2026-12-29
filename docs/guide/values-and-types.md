# Values and types

A program is much more useful when it can remember things for a moment, like the name of a song, how many cups of coffee are left, or whether the oven is warm. This chapter shows how to give those values names and how Pino keeps different kinds of information straight.

## Giving a value a name with `val`

Suppose you are writing a small note about your favorite drink. You can save each piece of information under a clear name using `val`.

<!-- check: ok -->
```pino
val drink = "Oat latte"
val size = 12
println(drink)
println(size)
```

Think of `val` as sticking a label onto a sealed jar. Once you write `val drink = "Oat latte"`, the name `drink` stays attached to that exact text. You can read it as many times as you like, and nothing can accidentally overwrite it later.

Choosing `val` by default makes programs much easier to trust. When you look back at a file a week later, you already know a `val` has not silently turned into something else halfway down the page.

## Changing a value with `var`

Some things genuinely change over time, like a score during a board game or the number of pages you have read today. For those, use `var` instead of `val`.

<!-- check: ok -->
```pino
var pages_read = 10
println(pages_read)
pages_read = 15
println(pages_read)
```

Notice that you only write `var` once, when creating the label. On the later line, `pages_read = 15` replaces the number inside it.

When you want to add to the current number, Pino gives you a friendly shortcut. Writing `pages_read += 5` means the same thing as `pages_read = pages_read + 5`. You can also use `-=` to subtract.

<!-- check: ok -->
```pino
var steps = 200
steps += 150
steps -= 50
println(steps)  # 300
```

## Four everyday kinds of values

Every value in Pino has a kind, usually called a type. You do not have to write the type out most of the time because Pino figures it out from what you gave it. Still, it helps to recognize the four everyday kinds you will meet everywhere.

| Type | What it holds | Example |
| :--- | :--- | :--- |
| `string` | Text inside double quotes | `"Lima"`, `"rainy day"` |
| `int` | Whole numbers without a decimal point | `0`, `42`, `-7` |
| `float` | Numbers with a decimal point | `3.5`, `19.95`, `-0.5` |
| `bool` | A yes-or-no answer | `true`, `false` |

If you ever want to write the type out to make your intention extra clear, place it right after the name.

<!-- check: ok -->
```pino
val city string = "Cusco"
val cups int = 3
val price float = 4.5
val open bool = true
println(city, cups, price, open)
```

Notice that `println` can take several values separated by commas and prints them on one line with spaces between them.

## Everyday arithmetic

You can add (`+`), subtract (`-`), and multiply (`*`) numbers just like on a calculator. Division has one thoughtful twist in Pino: a single slash `/` always produces a `float` so you never lose the decimal part by accident.

<!-- check: ok -->
```pino
val slices = 5
val people = 2
println(slices / people)   # 2.5
println(slices // people)  # 2
println(slices % people)   # 1
```

If you really want whole-number division that rounds down, write two slashes `//`. The `%` sign gives you the remainder left over after dividing. In the example above, five slices split between two people give two whole slices each and one slice left over.

## Putting values inside text

Joining text and numbers together happens constantly. Instead of gluing pieces with plus signs, you can drop any value directly inside double quotes by putting a `$` in front of its name.

<!-- check: ok -->
```pino
val dish = "Pancakes"
val servings = 4
val minutes = 15
println("$dish for $servings ready in $minutes minutes.")
```

This is called string interpolation. When you want to show a small calculation inside the text, wrap it in parentheses after the dollar sign, like `$(servings * 2)`.

<!-- check: ok -->
```pino
val apples = 3
val pears = 4
println("Total fruit: $(apples + pears)")
```

If you literally want a dollar sign on the screen, put a backslash before it (`\$`), as in `"Cost: \$5"`.

## What if you mix types by mistake?

Pino refuses to silently guess what you meant when types do not match. Trying to store a decimal number inside a label meant for a whole number produces a clear error before your program even runs.

<!-- check: PN3102 -->
```pino
val count int = 2.5
```

Catching mistakes like this early is Pino's way of watching your back. You can fix it right away instead of wondering why a total looks wrong later.

Next: [Making decisions](decisions.md).
