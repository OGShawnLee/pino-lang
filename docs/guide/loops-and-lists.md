# Loops and lists

Keeping one variable per item falls apart as soon as you have a whole shopping list or ten rounds of a game. Lists hold items in order, and loops let you walk through them without copying and pasting the same line over and over.

## Storing items in a list

In Pino, an ordered list is called a vector. You write it with square brackets, and commas between items are optional when everything is clear.

<!-- check: ok -->
```pino
var groceries = ["bread", "milk", "apples"]
groceries:push("tea")
println(groceries:len)
println(groceries[0])
println(groceries[3])
```

Use a colon (`:`) to ask a list to do something or report a detail. `groceries:push("tea")` adds `"tea"` to the end, and `groceries:len` tells you how many items are inside.

Notice that positions start at `0`, not `1`. The first item is `groceries[0]`, the second is `groceries[1]`, and the fourth is `groceries[3]`.

When you want to start with an empty list, write the brackets followed by the type of items it will hold.

<!-- check: ok -->
```pino
var playlist = []string
playlist:push("Sunny Morning")
playlist:push("Late Train")
println(playlist)
```

One small rule to remember: never leave a trailing comma after the last item in a list. Pino catches it right away and points to the extra comma.

<!-- check: PN2007 -->
```pino
val scores = [10, 20,]
```

## Repeating with one keyword: `for`

Many languages give you several different loop keywords such as `for` and `while`. Pino keeps things simple with a single word: `for`. Depending on what you write after `for`, it handles counting, repeating while a condition holds, or visiting every item in a list.

To repeat a fixed number of times, give `for` a number. Inside the block, `it` counts from `0` up to one less than that number.

<!-- check: ok -->
```pino
for 3 {
  println("Round $(it + 1)")
}
```

If you want to keep going while a condition stays true (what other languages call a `while` loop), write a yes-or-no condition after `for`.

<!-- check: ok -->
```pino
var water_ml = 600
for water_ml > 0 {
  println("Pouring 200 ml")
  water_ml -= 200
}
println("Kettle is empty.")
```

Be sure something inside the loop moves the condition toward `false`, otherwise the loop would never stop.

## Visiting every item in a list

To look at each item in order, write `for item in list`. Pino hands you one item at a time from start to finish.

<!-- check: ok -->
```pino
val tasks = ["Water plants", "Buy eggs", "Call Sam"]
for task in tasks {
  println("- $task")
}
```

If you also want the position number, put a second name in front of the item name.

<!-- check: ok -->
```pino
val songs = ["Opening", "Horizon", "Quiet Rain"]
for index, song in songs {
  println("$(index + 1). $song")
}
```

Inside the loop, `task` and `song` are read-only so you cannot accidentally alter the loop variable while walking through the list.

## Stopping early or skipping a step

Two short words give you extra control inside any `for` loop. `break` exits the loop right away, and `continue` jumps straight to the next turn.

<!-- check: ok -->
```pino
val readings = [19, 21, 0, 23]
for temp in readings {
  if temp == 0 {
    continue
  }
  if temp > 22 {
    println("Found warm reading: $temp")
    break
  }
  println("Reading: $temp")
}
```

Here the `0` is skipped quietly, `19` and `21` print normally, and the loop stops the moment it finds `23`.

## A small game score tracker

Let us put lists, `if`, and `for` together in a short program that totals points from a few rounds and picks out the best round.

<!-- check: ok -->
```pino
val rounds = [4, 9, 2, 7, 5]
var total = 0
var best = 0

for points in rounds {
  total += points
  if points > best {
    best = points
  }
}

println("Total points: $total")
println("Best round: $best")
```

This pattern—starting with an accumulator like `total = 0` and updating it inside a `for` loop—shows up in almost every real program you will ever write.

Next: [Functions](functions.md).
