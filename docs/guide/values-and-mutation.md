# Values and mutation

One of the most reassuring things about Pino is that changing one variable never quietly alters another. You can hand a list or a struct to another part of your program without wondering whether it will come back scrambled. This chapter explains how copying works, how `mut` makes intentional changes crystal clear, and how Pino keeps this fast without a garbage collector or a borrow checker.

## Assigning gives you an independent value

Suppose you save a shopping list, make a second variable from it as a backup, and then add one more item to the backup. In Pino, the original list stays untouched.

<!-- check: ok -->
```pino
var friday = ["bread", "milk"]
var weekend = friday
weekend:push("cheese")

println(friday)   # ["bread", "milk"]
println(weekend)  # ["bread", "milk", "cheese"]
```

Structs, maps, and sets all follow this exact same rule. You never have to wonder whether two names secretly point to the same hidden box in memory, and you never need to hunt for a `clone` or `deepcopy` helper.

<!-- check: ok -->
```pino
struct Note {
  mut text string
}

var draft = Note { text: "Hello" }
var copy = draft
copy:text = "Hello, world!"

println(draft:text)  # Hello
println(copy:text)   # Hello, world!
```

Because values have no secret identity, Pino compares them by their contents with `==`. Two lists with the same items are simply equal.

## Choosing between `val`, `val mut`, and `var`

You have three ways to bind a name, and one way to let a function update a caller's variable.

| Syntax | Reassign the name | Change contents inside | Good for |
| :--- | :--- | :--- | :--- |
| `val x = ...` | No | No | Anything that stays fixed (the default choice) |
| `val mut x = ...` | No | Yes | A list, map, or struct you fill up without replacing |
| `var x = ...` | Yes | Yes | Counters, totals, or anything you reassign |
| `mut` parameter | Yes, inside the call | Yes, caller sees it | A function meant to update your data |

Notice that `val` freezes both the name and everything inside it. If you try to add an item to a plain `val` list, Pino stops you right away.

<!-- check: PN3220 -->
```pino
fn main() {
  val fixed = [1, 2, 3]
  fixed:push(4)
}
```

Use `val mut` when you want to build up a list without ever replacing the whole list with a new one. The word order is always `val mut`, never `mut val`.

<!-- check: ok -->
```pino
fn main() {
  val mut items = []string
  items:push("tea")
  items:push("honey")
  println(items)
}
```

## Letting a function update your data with `mut`

By default, every input to a function is read-only. If you want a function to actually modify the variable you pass in, write `mut` in both places: on the function's parameter and at the call site.

<!-- check: ok -->
```pino
fn add_bonus(mut scores []int) {
  scores:push(5)
}

fn main() {
  var game = [10, 12]
  add_bonus(mut game)
  println(game)  # [10, 12, 5]
}
```

Marking `mut` at the call site might look like extra typing at first, yet it pays off quickly when reading unfamiliar code. Your eyes can tell immediately which calls only read a value and which ones are allowed to change it.

If you forget `mut` at the call site, Pino reminds you with a clear message.

<!-- check: PN3223 -->
```pino
fn add_bonus(mut scores []int) {
  scores:push(5)
}

fn main() {
  var game = [10, 12]
  add_bonus(game)
}
```

Pino also checks that you never hand the exact same variable twice as `mut` in a single call. That rule prevents subtle bugs where two parameters unexpectedly step on each other.

<!-- check: PN3226 -->
```pino
fn swap(mut a int, mut b int) {
  val temp = a
  a = b
  b = temp
}

fn main() {
  var x = 1
  swap(mut x, mut x)
}
```

## Mutable fields and methods on structs

Struct fields are read-only by default. To allow a field to change later, mark it `mut`. A method that changes any field of its struct is written `mut fn`.

<!-- check: ok -->
```pino
struct Counter {
  mut value int

  mut fn bump() {
    value += 1
  }
}

fn main() {
  var c = Counter { value: 0 }
  c:bump()
  c:bump()
  println(c:value)  # 2
}
```

Reading that struct, you know instantly that `bump` changes `value`, while any plain `fn` method can only inspect it.

## How Pino stays fast and safe

At this point you might wonder: if assigning a list gives me an independent copy, does Pino waste time duplicating huge lists all day long? No. Behind the scenes, Pino uses copy-on-write together with automatic memory tracking.

When you write `val backup = friday`, both names quietly share the same underlying memory as long as nobody changes anything. If you later edit `weekend`, Pino checks whether anyone else is still looking at that memory. If `friday` still needs it, Pino makes a real copy just in time. If you are the only owner—which is true most of the time—Pino updates the memory directly in place with zero extra copying.

When the last name holding a piece of memory goes away, Pino frees it immediately and cleanly. That means there is no garbage collector pausing your program and no borrow checker asking you to annotate lifetimes. You just think in simple, independent values.

## Linking items without tangled references

Because structs copy instead of sharing references, you do not link two records together by nesting pointers. Instead, keep all items in one flat list or a `Pool[T]` and refer to them by index or by a checked `Handle[T]`.

<!-- check: ok -->
```pino
struct Plant {
  pub name string
  pub mut watered bool
}

fn main() {
  var garden = Pool[Plant]
  val basil = garden:add(Plant { name: "Basil", watered: false })
  garden[basil]:watered = true
  println(garden[basil]:name, garden[basil]:watered)
}
```

If you ever remove a plant from the pool, its old handle stops being valid instead of silently pointing at a different plant that later takes its slot.

Next: [Projects and testing](projects-and-testing.md).
