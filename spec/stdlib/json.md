# JSON

The prelude provides this union and both functions without an import.

```pino
pub union JSON {
  Null
  Bool(bool)
  Number(float)
  String(string)
  Array([]JSON)
  Object(map[string, JSON])
}
```

## Signatures

| Member | Signature | Returns |
| :--- | :--- | :--- |
| `json_parse` | `json_parse(text string)` | `Result[JSON, string]` |
| `json_stringify` | `json_stringify(v JSON)` | `string` |

## Rules
- JSON-1: The global `JSON` union has the six variants shown above, in declaration order. Arrays and objects use ordinary copy-on-write collections. Inserting an earlier snapshot into its source preserves the snapshot. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-2: `json_parse(text)` accepts one complete UTF-8 JSON value and returns `Result::Success(value)`. Only space, tab, carriage return and line feed may surround the value. Each array or object adds one level of nesting, up to 64 inclusive. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-3: Numbers use JSON decimal syntax with an optional minus sign, no leading zero on multi-digit integers, and at least one digit in each fraction or exponent. Conversion rounds to the nearest finite IEEE-754 binary64 value with ties to even. Integers beyond 53 significant bits can lose precision. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-4: Strings and object keys decode JSON escapes, including paired UTF-16 surrogate escapes. An escaped NUL is part of the string and does not terminate it. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-5: Parsing rejects a UTF-8 BOM, malformed UTF-8, invalid escapes, lone surrogates, unescaped control characters, comments, trailing commas, trailing tokens, numeric overflow to infinity and nesting beyond 64 levels. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-6: When decoded keys are equal, the last value replaces the earlier one at the original insertion position (D-004). [src: spec/decisions/D-196-json-stdlib.md]
- JSON-7: `json_stringify(v)` returns compact JSON without surrounding whitespace or spaces between values. `Null` becomes `null` and booleans become `true` or `false`. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-8: Arrays preserve element order. Objects emit live entries in insertion order, skipping removed entries. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-9: Strings and keys escape `"` and `\` and use `\b`, `\f`, `\n`, `\r`, `\t` and lowercase `\u00xx` for the remaining U+0000 through U+001F controls. Other scalars remain unescaped, including `/`, HTML characters, U+2028 and supplementary characters. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-10: Finite numbers use the invariant shortest round-trip float spelling of TYPE-20, including `-0.0` for negative zero. [src: spec/decisions/D-196-json-stdlib.md]

## Errors
- JSON-E1: All invalid inputs to `json_parse` return `Result::Failure("Invalid JSON.")`. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-E2: `json_stringify` panics with `This value cannot be written as JSON.` for a non-finite number or more than 64 nested containers. [src: spec/decisions/D-196-json-stdlib.md]

## Examples

```pino
val value = json_parse("[true, null]") or { yield JSON::Null }
println(json_stringify(value))
```

This prints `[true,null]`. More examples are in `conformance/stdlib-json/`.
