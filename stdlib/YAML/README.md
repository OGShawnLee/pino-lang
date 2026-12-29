# STD::YAML

Read one YAML 1.2 configuration document into Pino's prelude `JSON` type.
Write deterministic block YAML with sorted keys and two-space indentation.

```pino
from STD::YAML import parse, stringify

fn main {
  val config = parse("app: shop\nports: [8080, 8443]\ncountry: no"):unwrap()
  val text = stringify(config)
  assert text == "app: shop\ncountry: no\nports:\n  - 8080\n  - 8443\n"
  println(text)
}
```

`parse(text)` returns `Result[JSON, YAMLError]`. Inspect the error's
one-based `line` and `col` and its `message`. Use spaces for indentation.
Duplicate keys and collections deeper than 64 levels produce errors.

The subset supports block mappings and sequences, lists of mappings,
single-line flow collections, comments and optional standalone `---` and
`...` markers. Single quotes double an embedded apostrophe. Double quotes
use JSON escapes, including Unicode escapes. Literal blocks (`|`) preserve
line breaks and folded blocks (`>`) join ordinary lines with spaces.
Append a minus sign to strip the final newline.

Empty values, `~` and `null` become JSON null. Booleans use `true` and
`false`. Words such as `yes`, `no`, `on` and `off` stay strings.
Decimal numbers and integers with `0x` or `0o` prefixes use JSON's
floating-point representation. Quote identifiers to
preserve leading zeros and integers beyond exact floating-point precision.

`stringify(value)` ends the document with a newline. It quotes ambiguous
strings and preserves empty collections. Comments, source order and the
original quoting style are discarded. Use string keys and finite numbers.
Anchors, aliases, tags, directives, complex keys and multi-document streams
are outside this subset.
