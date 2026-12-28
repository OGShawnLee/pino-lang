# D-201: Compile-time typed JSON serialization and deserialization

Status: accepted
Raised by: 180
Owner approval: 2026-12-27
Feature: spec/stdlib/json.md

## Question

How should Pino support strongly typed JSON decoding and encoding for user-defined structs without runtime reflection, macro boilerplate, or intermediate `JSON` DOM allocations?

## Decision

Pino adopts **Option B: automatic compile-time typed JSON** with a single optional ALL-CAPS `@@JSON(...)` attribute.

### Builtins

```text
json_decode[T](text string) -> Result[T, string]
json_encode(value T) -> string
```

Any struct whose non-skipped fields are recursively JSON-serializable works automatically with zero boilerplate. The compiler generates streaming C99 codec code directly over `runtime-re/pino_json.h` only for types actually passed to `json_decode[T]` or `json_encode(value)` — there is no runtime reflection.

### Supported types `T`

Eligibility is checked recursively and structurally at compile time:

- **Primitives:** `int`, `float`, `bool`, `string`, `byte` (JSON integer `0..255`), and `JSON` (pass-through dynamic subtree per `D-196`).
- **Collections and optionals:** `[]E` (JSON array), `map[string, V]` (JSON object with string keys), and `Option[E]` (`null` or an absent field decodes to `Option::None`; `Option::Some(v)` encodes `v`, and `Option::None` encodes `null` unless `omit_empty = true`).
- **Structs:** user-defined `struct` types whose non-skipped fields are recursively JSON-serializable.

Types containing opaque resources (`File`, `TCPStream`, `Channel`, `Task`), functions, closures, interfaces, `Pool`, or `Handle` are rejected at compile time.

### Attribute: `@@JSON(...)`

Pino provides one single ALL-CAPS attribute name `@@JSON(...)` (never lowercase `@@json`):

- **On a `struct`:** optional `@@JSON(rename_all = "camelCase" | "snake_case" | "PascalCase" | "kebab-case")` to transform default field wire names.
- **On a struct field:**
  - `@@JSON("custom_name")` or `@@JSON(rename = "custom_name")`: explicit JSON key name (overrides `rename_all`).
  - `@@JSON(skip = true)`: excluded from encoding and decoding. On decode, a skipped field uses its declared struct default or `Option::None`; a skipped field with neither a default value nor an `Option[T]` type is a compile-time error.
  - `@@JSON(omit_empty = true)`: omitted during encoding when `Option::None`, empty string `""`, empty `[]T`, or empty `map[string, V]`.
- Multiple options may be combined on a single field, for example `@@JSON("user_name", omit_empty = true)`.
- Invalid attribute arguments, unknown option keys, or duplicate effective wire field names on the same struct are compile-time errors.

### Decode semantics

- Unknown JSON object keys are ignored by default for forward-compatible microservices (matching Go `encoding/json`).
- Duplicate JSON keys in the input object follow `D-196` (the last key wins).
- Missing required fields (non-`Option[T]` with no struct field default) return `Result::Failure("Missing required JSON field '<wire_name>'.")`.
- Missing `Option[T]` fields decode to `Option::None`.
- Missing fields with a struct default expression use their default.
- Type mismatches return `Result::Failure("Expected <expected> for JSON field '<wire_name>'.")` (or a root type mismatch message).
- Invalid JSON syntax or nesting depth `> 64` returns `Result::Failure("Invalid JSON.")`, matching `D-196`.

### Encode semantics

- Streams directly through `PinoJsonWriter` (`runtime-re/pino_json.h`) in struct field declaration order without building an intermediate `union JSON` tree.
- Non-finite floats (`NaN`, `±Infinity`) or nesting depth `> 64` trigger a runtime panic with `"This value cannot be written as JSON."`, matching `D-196`.

## Rationale

Compile-time code generation over `pino_json.h` eliminates both annotation boilerplate on ordinary structs and the memory/CPU overhead of materializing an intermediate dynamic `JSON` union tree, while keeping strict compile-time safety, RFC 8259 / `D-196` conformance, and deterministic C99 output with zero reflection.
