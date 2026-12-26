# Values, not objects

Assigning a collection or struct gives you an independent value. Learn how to choose a binding and how to let a function change the caller’s data with `mut`.

## 1. Assigning copies

A vector, a map and a struct all behave the same way:

<!-- check: ok -->
```pino
fn main() {
  var a = [1, 2, 3]
  var b = a
  b:push(4)
  println(a)   # [1, 2, 3]
  println(b)   # [1, 2, 3, 4]
}
```

<!-- check: ok -->
```pino
fn main() {
  var stock = map[string, int] { "apples" -> 3 }
  var backup = stock
  stock["apples"] = 0
  println(stock["apples"])    # 0
  println(backup["apples"])   # 3
}
```

<!-- check: ok -->
```pino
struct Point {
  mut x int
  mut y int
}

fn main() {
  var p = Point { x: 1, y: 2 }
  var q = p
  q:x = 10
  println(p:x)   # 1
  println(q:x)   # 10
}
```

Sets and unions work the same way. You can reason about each value independently, even when Pino can avoid copying the data in memory. Section 5 explains how.

*Spec: VEC-19, MAP-13, SET-7, STRUCT-16, UNION-24, D-177.*

## 2. Four ways to declare and pass data

| | How you write it | Reassign it (`x = ...`) | Change what's inside | Use it for |
| :--- | :--- | :---: | :---: | :--- |
| `val` | `val x = [1, 2]` | no | no | Things that never change. The default choice. |
| `val mut` | `val mut x = []int` | no | yes | A collection or struct you fill up but never replace. |
| `var` | `var x = 0` | yes | yes | Counters, accumulators, anything you reassign. |
| `mut` parameter | `fn f(mut x []int)`, called as `f(mut a)` | yes, inside the function | yes, and the caller sees it | A function that changes its caller's data. |

Three things to know:

- **`val` is frozen all the way down.** A `val` vector can't be pushed to, and a `val` struct can't have its fields changed. JavaScript’s `const` and Java’s `final` only freeze the name. Pino's `val` freezes the contents too.
- **Plain parameters are read-only.** A `mut` parameter can change or replace the caller’s value. Both the declaration and the call must say `mut`. Even a `val mut` binding can be passed this way, though you can’t reassign it directly.
- **`mut` is never a fourth way to declare a variable.** It's a word that goes *after* `val`, or in front of a field, method or parameter.

Here are all four together:

<!-- check: ok -->
```pino
fn add_one(mut items []int) {
  items:push(1)
}

fn main() {
  val frozen = [1, 2, 3]
  val mut cache = []int
  var total = 0
  cache:push(7)
  total = total + 1
  add_one(mut cache)
  println(frozen)   # [1, 2, 3]
  println(cache)    # [7, 1]
  println(total)    # 1
}
```

And here is what the checker says when you cross a line:

<!-- check: PN3220 -->
```pino
fn main() {
  val frozen = [1, 2, 3]
  frozen:push(4)   # PN3220: Cannot mutate immutable variable 'frozen'
}
```

<!-- check: PN3229 -->
```pino
fn main() {
  val mut items = []int
  items:push(1)    # fine
  items = []int    # PN3229: Cannot reassign 'val mut' variable 'items'
}
```

<!-- check: PN3230 -->
```pino
fn main() {
  val mut count = 0   # PN3230: Type 'int' has nothing to mutate
  println(count)
}
```

`val mut` only makes sense for types that have something inside to change: vectors, maps, sets, pools, structs with a `mut` field, and interfaces with a `mut` member. For a number, a string or a union such as `Option`, use `val` or `var`.

<!-- check: PN3223 -->
```pino
fn bump(mut items []int) {
  items:push(1)
}

fn main() {
  var v = [0]
  bump(v)   # PN3223: must be marked 'mut' at the call site
}
```

<!-- check: PN3220 -->
```pino
fn bump(items []int) {
  items:push(1)   # PN3220: Cannot mutate immutable parameter 'items'
}

fn main() {
  var v = [0]
  bump(v)
}
```

The word order matters. `val mut` is right. `mut val` and `var mut` are both errors (PN2022), and the message tells you the fix:

<!-- check: PN2022 -->
```pino
fn main() {
  mut val items = []int   # PN2022: 'mut val' is not valid; write 'val mut' instead.
}
```

<!-- check: PN2022 -->
```pino
fn main() {
  var mut items = []int   # PN2022: 'var mut' is not valid; 'var' bindings are already mutable.
}
```

Start with `val`. Use `val mut` to fill a collection without replacing it, and `var` when you need to reassign it.

You can pass the same variable as `mut` in successive calls. **Within a single call**, the checker rejects two `mut` arguments that it can prove overlap (FN-E16, PN3226). That includes a whole struct and one of its fields, or the same variable twice as in `swap(mut x, mut x)`. If two indices can only be compared at run time, Pino checks them before the function runs.

<!-- check: PN3226 -->
```pino
fn swap(mut a int, mut b int) {
  val t = a
  a = b
  b = t
}

fn main() {
  var x = 1
  swap(mut x, mut x)   # PN3226: Cannot use 'x' twice as 'mut' in one call to 'swap'.
}
```

*Spec: VAR-1, VAR-2, VAR-12, VAR-13, VAR-E1, VAR-E10, VAR-E12, VAR-E13, FN-1, FN-32 to FN-36, FN-E14 to FN-E16, LEX-2, D-177, D-180, D-183, D-184.*

## 3. `mut` on struct fields, methods, interfaces and `pub`

Struct fields are read-only by default. To let code change a field, mark it `mut`. A method that changes the struct is a `mut fn`.

<!-- check: ok -->
```pino
struct Counter {
  mut count int
  step int

  mut fn tick() {
    count += step
  }

  fn doubled() int {
    return count * 2
  }
}

fn main() {
  var c = Counter { count: 0, step: 2 }
  c:tick()
  c:tick()
  println(c:doubled())   # 8
  println(c:count)       # 4
}
```

A few rules, each with the error it gives:

- A field without `mut` can't be changed, even on a `var` (PN3221).
- A plain `fn` method can't change `self` (PN3222). Write `mut fn` if it should.
- Calling a `mut fn` needs a `var` (or `val mut`) receiver, not a `val` (PN3220).
- Inside a `mut fn` you can change `mut` fields, but you can't reassign `self` itself.

<!-- check: PN3221 -->
```pino
struct Counter {
  count int
}

fn main() {
  var c = Counter { count: 0 }
  c:count = 5   # PN3221: Cannot mutate read-only field 'count'
}
```

<!-- check: PN3222 -->
```pino
struct Counter {
  mut count int

  fn tick() {
    count += 1   # PN3222: Cannot mutate 'self' inside non-mutating method
  }
}

fn main() {
  var c = Counter { count: 0 }
  c:tick()
}
```

**Interfaces** can ask for `mut` too: a `mut fn` method, or a `mut` property. A struct that has a `mut` field can fill a read-only property. A `mut` property needs a `mut` field. A `mut fn` in an interface accepts either a `mut fn` or a plain `fn`. A plain interface method won't accept a `mut fn`.

To pass an interface value as `mut`, keep it in an interface-typed variable:

<!-- check: ok -->
```pino
interface Resettable {
  mut hits int
  mut fn reset()
}

struct Counter {
  mut hits int

  mut fn reset() {
    hits = 0
  }
}

struct Noop {
  mut hits int

  fn reset() {
  }
}

fn clear_all(mut r Resettable) {
  r:reset()
}

fn main() {
  var a Resettable = Counter { hits: 3 }
  var b Resettable = Noop { hits: 1 }
  clear_all(mut a)
  clear_all(mut b)
  println(a:hits)   # 0
}
```

<!-- check: PN3108 -->
```pino
interface Reader {
  fn step()
}

struct Bad {
  mut fn step() {
  }
}

fn use_reader(r Reader) {
}

fn main() {
  use_reader(Bad {})   # PN3108: method 'step' must not be 'mut'
}
```

**`pub mut`.** Visibility and mutability are separate. `pub` lets other modules read a field. `pub mut` lets them read it and change it (when they hold a mutable value). `pub` always comes first. `mut pub` is an error (PN2022).

Save these files as `modules/Shapes.pino` and `main.pino`.

<!-- check: ok group=shapes file=modules/Shapes.pino -->
```pino
module Shapes

pub struct Sprite {
  pub mut x int
  pub name string
  mut hp int
}

pub fn make(name string) Sprite {
  return Sprite { x: 0, name: name, hp: 3 }
}
```

<!-- check: ok group=shapes file=main.pino -->
```pino
import Shapes

fn main() {
  var s = Shapes::make("hero")
  s:x += 1
  println(s:x)        # 1
}
```

Callers can update `s:x`, read `s:name` and have no access to `s:hp`. To let callers read the current health while keeping writes private, add a `pub fn` getter.

<!-- check: PN2022 -->
```pino
struct Sprite {
  mut pub x int   # PN2022: 'mut' must appear after 'pub' ('pub mut')
}

fn main() {
}
```

*Spec: STRUCT-2, STRUCT-4 to STRUCT-9, STRUCT-20, STRUCT-E15, STRUCT-E16, STRUCT-E17, STRUCT-E18, IFACE-1, IFACE-4 to IFACE-6, IFACE-E7, D-163, D-179.*

## 4. Link data with IDs

Because storing something stores a **copy**, you can't keep a "pointer" to a struct by putting it inside another struct. This is the biggest thing to unlearn if you come from Python, Java or JavaScript.

<!-- check: ok -->
```pino
struct Enemy {
  mut hp int
}

struct Hero {
  mut target Enemy
}

fn main() {
  var goblin = Enemy { hp: 10 }
  var hero = Hero { target: goblin }
  hero:target:hp = 6
  println(goblin:hp)         # 10
  println(hero:target:hp)    # 6
}
```

The hero holds a copy of the goblin. To make a hit affect the original enemy, keep all enemies in one vector and store the target’s index.

<!-- check: ok -->
```pino
struct Enemy {
  name string
  mut hp int
}

struct World {
  mut enemies []Enemy
  mut target int

  mut fn hit(damage int) {
    enemies[target]:hp -= damage
  }
}

fn main() {
  var world = World {
    enemies: [Enemy { name: "goblin", hp: 10 }, Enemy { name: "orc", hp: 30 }],
    target: 0
  }
  world:hit(4)
  println(world:enemies[0]:hp)   # 6
}
```

Now `world:target` selects enemy number 0. But what if removing an enemy changes the indices?

A **handle** is an ID that lets a pool check whether an entry is still valid. A `Pool[T]` gives you a `Handle[T]` for each value you add. Removing that value invalidates the handle, even if a new enemy later takes the same slot.

<!-- check: ok -->
```pino
struct Enemy {
  pub mut hp int
}

fn main() {
  var enemies = Pool[Enemy]
  val goblin = enemies:add(Enemy { hp: 10 })
  enemies[goblin]:hp -= 4
  println(enemies[goblin]:hp)   # 6
}
```

See [Idiomatic patterns](patterns.md) for a way to check a handle before using it.

*Spec: D-177 ("Linked-data caveat"), STRUCT-16.*

## 5. Advanced · When does Pino copy data?

**Logical independence** is the guarantee. After `val snapshot = scores`, changing `scores` leaves `snapshot` unchanged. Passing `mut scores` lets a function update the caller’s `scores`. The snapshot still keeps its original value.

**Copy-on-write** is how Pino avoids unnecessary copies. Two independent vectors can share their **backing storage**, the memory that holds their elements. Reading through a plain parameter doesn’t copy the elements. A write through a `mut` parameter updates uniquely owned storage in place. If another live value still shares the storage, Pino first detaches the vector being changed by copying the shared data.

<!-- check: ok -->
```pino
fn award(mut scores []int) {
  scores[0] += 1
}

fn main() {
  var scores = [7, 4]
  award(mut scores)
  val snapshot = scores
  award(mut scores)
  println(snapshot)   # [8, 4]
  println(scores)     # [9, 4]
}
```

The first call can update the only vector in place. The second must preserve `snapshot`. Both calls use the same `mut` syntax.

If all you need is a total, compute it before changing the vector. Keeping the number lets Pino reuse the vector’s storage.

<!-- check: ok -->
```pino
fn total(items []int) int {
  var sum = 0
  for x in items {
    sum += x
  }
  return sum
}

var scores = [7, 4]
val before = total(scores)
scores[0] += 1
println(before)          # 11
println(total(scores))   # 12
```

Growing a vector can still require more memory, even with a single owner.

*Spec: D-177, VEC-19.*

## 6. Advanced · Module-level state

An imported module can keep a private top-level `var` or `val mut`. Within one running program, all callers share a single instance of that module’s state. Here each call to `Ids::new_id()` advances the same counter.

Save the module as `modules/Ids.pino` and the caller as `main.pino`.

<!-- check: ok group=ids file=modules/Ids.pino -->
```pino
module Ids

var next = 1
val mut seen = []int

pub fn new_id() int {
  val id = next
  next = next + 1
  seen:push(id)
  return id
}

pub fn count() int {
  return seen:len
}
```

<!-- check: ok group=ids file=main.pino -->
```pino
import Ids

fn main() {
  println(Ids::new_id())   # 1
  println(Ids::new_id())   # 2
  println(Ids::count())    # 2
}
```

**Not allowed:**

- `pub var` and `pub val mut`. Expose operations through a `pub fn`. A frozen `pub val` is allowed.
- A top-level `var` or `val mut` in the **main file of a program** (a file with `fn main`). A single-file *script* without `fn main` may have them.

<!-- check: PN3007 -->
```pino
module Ids

pub var next = 1   # PN3007: Top-level 'var' cannot be marked 'pub'
```

<!-- check: PN3410 -->
```pino
var next = 1   # PN3410: Top-level variable 'next' must be declared with 'val' in program mode

fn main() {
  println(next)
}
```

**Prefer passing state.** Keep your state in `main`, or in a `Context` struct, and hand it to the functions that need it with `mut`:

<!-- check: ok -->
```pino
struct Context {
  mut next_id int
  mut log []string
}

fn new_id(mut ctx Context) int {
  val id = ctx:next_id
  ctx:next_id += 1
  ctx:log:push("made id $id")
  return id
}

fn main() {
  var ctx = Context { next_id: 1, log: []string }
  println(new_id(mut ctx))   # 1
  println(new_id(mut ctx))   # 2
  println(ctx:log:len)       # 2
}
```

A call to `Ids::new_id()` changes hidden state. Passing `mut ctx` makes the change visible and lets you create independent counters.

**Tests start fresh.** `pino test` initializes the program and its imported modules again for every `test` block (TEST-4). Calls within one test share the module’s counter. The next test starts at 1. See [Testing](testing.md).

**Concurrency and threading are unreleased (planned for 0.6+).** Pino 0.5 has no rules for sharing module state across threads.

*Spec: VAR-7, VAR-12, MAIN-3, MAIN-E3, MOD-5, MOD-E9, TEST-4, D-182, D-183.*

## 7. `===` and `!==` are gone

Python’s `is` asks whether two names refer to the same object. Pino compares values by their contents with `==`.

<!-- check: ok -->
```pino
val a = [1, 2]
val b = a
println(a == b)   # true
```

<!-- check: PN2023 -->
```pino
val a = [1, 2]
val b = a
println(a === b)   # PN2023: Identity operator '===' has been removed; use '=='.
```

*Why:* values don't have an identity. `val b = a` is a separate (logical) copy, so "is it the same object?" has no meaningful answer, and asking it would leak whether the compiler has done a real copy yet. `==` compares contents, all the way down, for vectors, maps, structs and unions.

*Spec: EQ-1 to EQ-9, EQ-13, EQ-E1, D-178.*

## 8. What collection methods return

A mutating method changes its receiver, the value before `:`. Its return type tells you what you get back.

- Vector `push` and `add`, set `add` and `remove`, and collection `clear` and `reserve` return `void`. You can’t chain these calls. Returning the collection for chaining would introduce a hidden logical copy.
- Vector `pop` and map or pool `remove` return an `Option`. A successful removal gives you `Option::Some(removed)`. If there’s nothing to remove, you get `Option::None` and the collection stays unchanged.
- Pool `add` returns a handle to the new entry.

<!-- check: ok -->
```pino
var v = []int
v:push(1)
v:push(2)
println(v)   # [1, 2]
```

<!-- check: PN3208 -->
```pino
var v = []int
v:push(1):push(2)   # PN3208: Type 'void' does not have method 'push'
```

<!-- check: ok -->
```pino
var scores = [7]
println(scores:pop())   # Option::Some(7)
println(scores:pop())   # Option::None

var points = map[string, int] { "Ada" -> 4 }
println(points:remove("Ada"))   # Option::Some(4)
println(points:len)             # 0

var players = set[string] { "Ada" }
players:remove("Ada")
println(players:len)   # 0
```

*Spec: VECLIB-5, VECLIB-8, VECLIB-28, VECLIB-29, VECLIB-E1, MAPLIB-6, MAPLIB-8, MAPLIB-9, SETLIB-3, SETLIB-4, SETLIB-10, SETLIB-11, POOLLIB-3, POOLLIB-4, D-181.*

## 9. Where Pino shines, and where it's weaker

**Pino is a good fit for:**

- network services and command-line tools
- compilers and interpreters (trees and tables, built from plain data)
- games with one central state (a `World` with vectors of things, updated each frame)
- data pipelines
- teaching: the model is small, and what you see is what you get

**Pino is weaker for:**

- **object webs**, where many objects point at each other
- **GUI trees with parent pointers**
- **hard real-time** work, where a surprise copy is not acceptable
- **shared-memory concurrent structures**, which need shared mutable state that Pino's value model deliberately doesn't have

You can still build these in Pino with IDs and flat containers (see section 4), but the language isn't going to make it feel natural.

*Spec: D-177 ("Where Pino shines vs. where it is weaker").*

## Coming from...

> - **Python:** `b = a` shares one list there. Here `var b = a` gives you your own, so `b:push(4)` leaves `a` alone. There's no `copy.deepcopy` and no `:clone()`, because you never need one.
> - **JavaScript:** `const` only stops you reassigning; the array or object inside can still change. `val` freezes everything inside as well, and `val mut` lets you fill a collection without reassigning the binding directly. Objects aren't shared references, so two names never see each other's changes.
> - **Go:** Assigning a Go slice or map can leave changes visible through both names. Assigning a Pino vector or map gives each name an independent value. For updates through a parameter, write `f(mut x)` where Go would use `f(&x)`.
> - **Rust:** Think of `val` and `var` as roughly like `let` and `let mut`. Pino lets a function update a caller’s value with `mut`. To link structs, store an index or a handle.

Prev: [Getting started](getting-started.md) · Next: [Things that surprise newcomers](surprises.md).
