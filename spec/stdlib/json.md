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
| `json_decode` | `json_decode[T](text string)` | `Result[T, string]` |
| `json_encode` | `json_encode(value T)` | `string` |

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
- JSON-11: `json_decode[T](text)` and `json_encode(value)` work automatically on eligible types `T` without boilerplate by generating streaming codec code over `runtime-re/pino_json.h` only when called and with no runtime reflection. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-12: Recursively eligible types `T` are `int`, `float`, `i32`, `u32`, `u64`, `f32`, `f16` ([NUM-15 to NUM-17](../features/numeric.md)), `bool`, `string`, `byte` (JSON integer `0..255`), `JSON` (pass-through dynamic subtree), `[]E`, `map[string, V]`, `Option[E]`, and user-defined structs whose non-skipped fields are recursively eligible. [src: spec/decisions/D-208-fixed-width-numbers.md; spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: native typed JSON outside the frozen C# suite]
- JSON-13: Structs and fields accept the single optional ALL-CAPS `@@JSON(...)` attribute (`rename_all = "camelCase" | "snake_case" | "PascalCase" | "kebab-case"` on structs; `"custom_name"` or `rename = "custom_name"`, `skip = true`, and `omit_empty = true` combinable on fields), and lowercase `@@json` is not used. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-14: On `json_decode[T]`, unknown JSON object keys are ignored, duplicate keys follow last-key-wins (JSON-6), missing `Option[E]` fields decode to `Option::None`, and missing fields with a struct default expression use their default. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-15: On `json_decode[T]`, `null` decodes `Option[E]` to `Option::None`, and `@@JSON(skip = true)` fields are excluded from encoding and decoding while using their declared default or `Option::None` on decode. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-16: `json_encode(value)` streams directly through `PinoJsonWriter` in struct field declaration order without building an intermediate `JSON` tree, encoding `Option::Some(v)` as `v` and `Option::None` as `null` unless `omit_empty = true`. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-17: A field annotated with `@@JSON(omit_empty = true)` is omitted during `json_encode` when its value is `Option::None`, empty string `""`, empty `[]E`, or empty `map[string, V]`. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]

## Errors
- JSON-E1: All invalid inputs to `json_parse` return `Result::Failure("Invalid JSON.")`. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-E2: `json_stringify` panics with `This value cannot be written as JSON.` for a non-finite number or more than 64 nested containers. [src: spec/decisions/D-196-json-stdlib.md]
- JSON-E3: Passing an ineligible type `T` (containing opaque resources such as `File`, `TCPStream`, `Channel`, or `Task`, functions, closures, interfaces, `Pool`, or `Handle`), invalid `@@JSON(...)` arguments, unknown option keys, duplicate effective wire names on the same struct, or a `skip = true` field without a default or `Option[E]` type is a compile-time error. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-E4: `json_decode[T]` returns `Result::Failure("Invalid JSON.")` for invalid JSON syntax or nesting beyond 64 levels, `Result::Failure("Missing required JSON field '<wire_name>'.")` for missing required fields, and `Result::Failure("Expected <expected> for JSON field '<wire_name>'.")` (or a root type mismatch message) for type mismatches. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]
- JSON-E5: `json_encode(value)` panics with `This value cannot be written as JSON.` for non-finite floats (`NaN`, `±Infinity`) or nesting beyond 64 levels. [src: spec/decisions/D-201-typed-json-serde.md, runtime-re/pino_json.h] [no-case: compile-time typed JSON contract pending implementation in ticket 182]

## Examples

```pino
val value = json_parse("[true, null]") or { yield JSON::Null }
println(json_stringify(value))
```

This prints `[true,null]`. More examples are in `conformance/stdlib-json/`.
