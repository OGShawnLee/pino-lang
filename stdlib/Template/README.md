# STD::Template

Compile a template once and render it with JSON data for each request.

```pino
from STD::Template import Engine, compile

fn main {
  var engine = Engine {}
  engine:register("row", "<li>{{loop.index1}}. {{item.name | trim}}</li>"):unwrap()
  val page = compile("<ul>{% for item in items %}{% include \"row\" %}{% endfor %}</ul>"):unwrap()
  val data = json_parse("{\"items\":[{\"name\":\" A & B \"}]}"):unwrap()
  println(engine:render(page, data):unwrap())
}
```

The output is `<ul><li>1. A &amp; B</li></ul>`. To build data directly, use
`ctx_object(map[string, JSON] { "name" -> ctx_str("Ada") })`, `ctx_list`,
`ctx_int`, `ctx_float` and `ctx_bool`.

- `{{ user.name | trim | upper }}` escapes HTML text after filtering.
  `{{{ trusted }}}` bypasses escaping. Use raw output only for trusted content.
  HTML escaping alone cannot validate URLs or encode JavaScript or CSS.
  For plain text use `Engine { mode: Mode::Plain }`.
- Missing paths render as empty strings. Filters run left to right.
  `default("guest")` replaces falsy values. `len` counts characters, array
  elements or object keys. `json`, `lower`, `upper` and `trim` produce strings.
- `{% if not user.active %}Inactive{% else %}Active{% endif %}` accepts a
  path with optional negation. Missing values, null, false, zero and empty
  strings, arrays and objects are falsy. The else branch is optional.
- Loops visit arrays and restore outer bindings on exit. Use `loop.index`
  (zero-based), `loop.index1`, `loop.first` and `loop.last`.
  Partials inherit current bindings. `{# comments #}` emit nothing.

`compile`, `register` and `render` return results with `TemplateError` on
failure. Its line and column are one-based within the source containing
the tag. The engine defaults to `max_include_depth: 16` and
`max_output_bytes: 1048576` across the whole render, including partials.
Set these fields when constructing the engine.
