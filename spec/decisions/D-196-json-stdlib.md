# D-196: JSON standard library representation and codec contract

Status: accepted
Raised by: 134
Owner approval: 2026-12-25
Feature: spec/stdlib/builtins.md

## Question

What prelude type, parsing contract, duplicate-key rule, numeric representation, and serialization behavior should Pino 0.6 specify for JSON?

## Decision

### Prelude API

Pino 0.6 defines `JSON` and two global prelude functions (using the ALL-CAPS acronym rule from `D-195`):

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

```text
json_parse(text string) -> Result[JSON, string]
json_stringify(v JSON) -> string
```

`JSON` is ordinary immutable data (`UNION-24`): collections terminate inline containment, so the union remains inline (`IsRecursiveUnion == false`), with copy-on-write snapshots and normal local RC. No parent links, foreign DOM handles, or cycle collector are introduced.

### Parsing contract

- **Input:** exactly one complete UTF-8 JSON value with at most **64** nested containers (arrays/objects).
- **Numbers:** validate JSON number grammar before conversion. Store IEEE-754 binary64 finite numbers; values beyond 53 significant binary bits round to the nearest binary64 value. Overflow to infinity or non-finite results are parse failures.
- **Strict rejections:** reject UTF-8 BOM, malformed UTF-8, lone surrogates, invalid escapes, unescaped control characters (`U+0000`–`U+001F`), comments, trailing commas, and trailing non-whitespace tokens.
- **Strings and escapes:** combine valid UTF-16 surrogate pairs into scalar UTF-8 bytes and preserve escaped NUL (`\u0000`) by byte length.
- **Duplicate keys:** duplicate decoded object keys replace the previous value in place (`D-004`), so the last duplicate wins.
- **Normalized errors:** all invalid inputs—including numeric overflow and nesting depth `> 64`—return `Result::Failure("Invalid JSON.")` with no host exception text.

### Serialization contract

- **Format:** compact deterministic output with no pretty-printing mode. Object entries are emitted in live insertion order.
- **Escaping:** escape `"`, `\`, and control characters identically across C and VM (short escapes `\b`, `\f`, `\n`, `\r`, `\t` where defined, otherwise lowercase `\u00xx`); preserve all other valid UTF-8 scalars unescaped (including HTML characters, `U+2028`, and supplementary scalars).
- **Numbers:** emit finite binary64 values using `pino_f64_to_str` / `PinoVm.FormatFloat` spellings, including negative zero (`-0`), with an invariant C numeric locale.
- **Invalid constructed values:** manually constructed non-finite floats (`NaN`, `Inf`, `-Inf`) or container nesting depth `> 64` trigger a runtime panic with `"This value cannot be written as JSON."` rather than silently losing data.

## Rationale

Modeling `JSON` as a plain prelude union gives callers full pattern matching, immutable snapshots, and zero foreign-handle lifetimes across both the C and VM backends. Strict UTF-8 validation, normalized parse errors, deterministic insertion-order output, and explicit panics on invalid constructed values keep C (`pino_json.c/.h`) and VM (`Utf8JsonWriter` / `JsonDocument`) behavior byte-for-byte identical.
