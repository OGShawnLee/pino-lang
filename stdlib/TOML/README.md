# TOML

Read workspace manifests and configuration files into a `map[string, TOMLValue]`.

```pino
from STD::TOML import parse, get_string_array, get_int, stringify

fn main {
  val doc = parse("[workspace]\nmembers = ['api', 'core']\njobs = 4") or { panic(err) }
  val members = get_string_array(doc, "workspace.members"):unwrap()
  println(members:join(", "), get_int(doc, "workspace.jobs"):unwrap_or(1))
  println(stringify(doc))
}
```

`parse` accepts comments, bare and quoted keys, dotted paths, tables, arrays of tables, inline tables, nested arrays, basic and literal strings (including multiline forms), booleans, signed decimal integers, hexadecimal, octal, binary and decimal floats. Invalid syntax and conflicting definitions return a one-based `line:column` message. Dates, times and special floating-point values are outside this subset. Paths and nested values are bounded to 128 levels each.

`get_string`, `get_int`, `get_float`, `get_bool`, `get_string_array` and `get_table` return `Option`. A missing key or wrong type returns `None`. Use map indexing for literal keys containing dots. Match `TOMLValue::Array` and `TOMLValue::Table` for mixed or nested data.

`stringify` sorts keys and emits nested maps as inline tables. This preserves the value structure while discarding comments, source ordering and the original choice of table syntax.
