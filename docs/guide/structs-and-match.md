# Structs and match

Once your program keeps track of a few details that belong together—like a song's title, artist, and length—juggling separate variables quickly gets messy. Pino lets you bundle related fields into a `struct`, model distinct choices with a `union`, and handle every choice safely with `match`.

## Grouping details with `struct`

A `struct` defines a custom shape for your data. Names of types in Pino always start with a capital letter, which makes them easy to spot in any file.

<!-- check: ok -->
```pino
struct Book {
  title string
  pages int
  finished bool
}

val novel = Book { title: "The Harbor", pages: 240, finished: false }
println(novel:title)
println("$(novel:pages) pages")
```

To read a field on a value, use a colon (`:`), just like `novel:title`. When building a `Book`, Pino asks you to name every field so you never forget one by accident. If a local variable already has the same name as the field, you can write just `title` instead of `title: title`.

## Giving a struct its own actions

A function written inside a `struct` is called a method. Inside a method, you can refer to the struct's fields directly by their names, without writing `this` or `self` in front of every field.

<!-- check: ok -->
```pino
struct Recipe {
  name string
  servings int
  minutes int

  fn summary() string {
    return "$name ($servings servings, $minutes min)"
  }
}

val soup = Recipe { name: "Tomato soup", servings: 4, minutes: 25 }
println(soup:summary())
```

That keeps short helpers right beside the data they describe. If a parameter ever happens to share a name with a field, you can still reach the field explicitly with `self:name`.

## Fixed choices with `enum`

When a value can only be one of a small, fixed list of labels, use an `enum`. You pick one of its options using a double colon (`::`) after the type name.

<!-- check: ok -->
```pino
enum Size { Small Medium Large }

val order = Size::Medium
println(order)
```

Notice the visual pattern Pino keeps everywhere: `:` reaches inside a single value (`soup:name`), while `::` reaches into a type or module (`Size::Medium`).

## Choices that carry extra data with `union`

Sometimes each option needs a slightly different piece of information. For a delivery update, "preparing" needs no extra text, "on the way" needs a number of minutes, and "delivered" needs who signed for it. A `union` captures that shape cleanly.

<!-- check: ok -->
```pino
union Delivery {
  Preparing
  OnTheWay(int)
  Delivered(string)
}

val status = Delivery::OnTheWay(12)
println(status)
```

A `union` guarantees that a `Delivery` is always in one valid state at a time. You can never have a half-built record where minutes are filled in for a package that was already delivered.

## Handling every case with `match`

To inspect a `Delivery`, an `enum`, or even a plain number, use `match`. Each possible case starts with `when`.

<!-- check: ok -->
```pino
union Delivery {
  Preparing
  OnTheWay(int)
  Delivered(string)
}

fn describe(d Delivery) string {
  return match d {
    when Delivery::Preparing -> "Packing your order."
    when Delivery::OnTheWay(mins) -> "Arriving in $mins minutes."
    when Delivery::Delivered(who) -> "Left with $who."
  }
}

println(describe(Delivery::OnTheWay(12)))
```

Notice there is no `else` branch here because Pino can prove you covered every single option of `Delivery`. If you add a new variant later, the checker gently points to every `match` that needs updating.

When matching on numbers or text—where there are infinitely many possible values—add an `else` arm at the end to cover everything else.

<!-- check: ok -->
```pino
fn place_label(rank int) string {
  match rank {
    when 1 { return "First place" }
    when 2, 3 { return "Top three" }
    else { return "Finisher" }
  }
}

println(place_label(2))
```

In Pino, `else` is always the catch-all inside `match`. A bare variable name in `when` is rejected so you never accidentally shadow a name when you meant to check a value.

<!-- check: PN3314 -->
```pino
fn show(n int) {
  match n {
    when 1 { println("one") }
    when other { println("many") }
    else { println("other") }
  }
}
```

Next: [Missing values and errors](missing-values-and-errors.md).
