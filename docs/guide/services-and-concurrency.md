# Services and concurrency

Everything you have learned so far—values, structs, `Option`, `Result`, modules, and tests—scales straight into real network services and background work. In this final chapter, we will serve JSON over HTTP and pass messages safely between concurrent tasks.

## Working with JSON using `@@JSON`

Pino can turn a struct directly into JSON text and read JSON back into a struct. Attach `@@JSON` when you want to rename fields between Pino's snake_case and a JSON API's camelCase.

<!-- check: ok -->
```pino
@@JSON(rename_all = "camelCase")
struct TeaOrder {
  order_id int
  tea_name string
  iced bool
}

fn main() {
  val order = TeaOrder { order_id: 7, tea_name: "Jasmine", iced: true }
  val text = json_encode(order)
  println(text)
  val back = json_decode[TeaOrder](text) or { return }
  println(back:tea_name)
}
```

When decoding JSON from outside your program, `json_decode` returns a `Result`, so malformed input never crashes your service silently.

## A tiny JSON API with `STD::REST`

Pino's standard library includes `STD::REST`, a clean HTTP router and server built directly in Pino. You define your routes, attach handlers that return an `HTTPResponse`, freeze the router, and start listening.

<!-- check: ok no-run -->
```pino
from STD::REST import Context, Router, Server

@@JSON(rename_all = "camelCase")
struct Note {
  note_id string
  text string
}

fn create_note(c Context) HTTPResponse {
  val body = c:json[Note]() or { return c:status(400):send_text("Invalid JSON.") }
  if body:text:trim() == "" {
    return c:status(422):send_text("Note text cannot be empty.")
  }
  return c:status(201):send_json(body)
}

fn routes() Result[fn (HTTPRequest) -> HTTPResponse, IOError] {
  val mut r = Router::new()
  r:post("/api/notes", create_note)
  return r:freeze()
}

fn main() Result[void, IOError] {
  val app = Server::new(routes)
  return app:listen(":8080")
}
```

Calling `Server::new(routes)` and `app:listen(":8080")` binds to `127.0.0.1:8080` so your machine handles local requests safely by default. Because routes are frozen before requests arrive, Pino handles incoming traffic without mutating the routing table at runtime.

## Running background work with `spawn`

When two pieces of work can happen at the same time, start a background task with `spawn fn { ... }`. Call `join()` on the returned task to wait for its answer.

<!-- check: ok -->
```pino
fn slow_double(n int) int {
  return n * 2
}

fn main() {
  val first = spawn fn { return slow_double(21) }
  val second = spawn fn { return slow_double(10) }
  println(first:join() + second:join())  # 62
}
```

Because Pino values are logically independent, each spawned task works on its own safe snapshot of the data it uses. Two tasks never accidentally scribble over the same list or struct in memory.

## Passing messages with `channel`

When a background task needs to send more than one result back, create a `Channel` with a fixed capacity using `channel[T](capacity)`. One side calls `send`, and the other calls `recv`.

<!-- check: ok -->
```pino
fn main() {
  val inbox = channel[string](2)
  val worker = spawn fn {
    inbox:send("Water boiled")
    inbox:send("Tea steeped")
    inbox:close()
    return true
  }
  for {
    val msg = inbox:recv() or { break }
    println(msg)
  }
  val _ = worker:join()
}
```

When the worker finishes and calls `inbox:close()`, `recv()` returns `Option::None`, letting the `for` loop stop cleanly. Keeping communication explicit through channels makes concurrent code much easier to reason about than shared locks.

## Coming from Python, Go, or Rust

If you already know another language, a few quick mental swaps will make Pino feel familiar right away.

From Python, the biggest surprise is that `b = a` gives you an independent list instead of sharing the same one, and `Option` and `Result` replace `None` and exceptions. You also get compiled native speed and built-in checks before the program runs.

From Go, `for` covers every loop style, `mut` replaces pointer parameters like `f(&x)`, and maps and sets always keep insertion order. There is no `nil`, and assigning a slice or map never leaks edits back through the old variable.

From Rust, `val` and `var` feel close to `let` and `let mut`, `Option` and `Result` with `?` work much the same way, and `match` requires every union case to be handled. Instead of tracking lifetimes with a borrow checker, you pass values freely and let Pino manage copies and memory behind the scenes.

Back to the [Pino guide](README.md).
