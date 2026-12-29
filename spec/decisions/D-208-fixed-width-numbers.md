# D-208: Fixed-width numbers (Daedalus)

Status: accepted
Raised by: 224-design
Feature: spec/features/numeric.md, spec/features/types.md, spec/features/lexical.md, spec/features/equality.md, spec/features/loops.md, spec/stdlib/json.md, spec/stdlib/concurrency.md

## Question

Should Pino add five fixed-width primitives with explicit conversions, wrapping integer arithmetic and binary32 arithmetic for half values, and how should collections handle NaN keys?

## Evidence

- TYPE-9 allows implicit widening from `int` to `float` (`spec/features/types.md:18`). The signed shift tests cover sign extension through bit 63 (`self-host/test/bitwise_tcp_test.pino:34`).
- The compiler classifies copyable scalars in `self-host/modules/Types.pino:131` and generates vector element widths in `self-host/modules/CEmitter/abi.pino:334`.
- JSON-12 lists eligible numeric types (`spec/stdlib/json.md:37`). The number callback takes a `double` (`runtime-re/pino_json.h:40`), which cannot distinguish every adjacent integer above 2^53.

## Options

Extending implicit promotion would shorten mixed expressions but could silently lose integer precision. Checking every integer overflow would catch accidental wraparound but complicate modular arithmetic.

**Recommended default** — Add independent `i32`, `u32`, `u64`, `f32` and `f16` types. Preserve existing `int` and `float` rules.

- Require explicit casts, with no suffixes, contextual literal typing or implicit widening for new types. For example, `u32(1) + 1` fails. Allow direct decimal magnitudes through `u64(18446744073709551615)`.
- Wrap integer casts modulo the destination width and integer addition, subtraction and multiplication modulo the operand width. Trap on zero divisors, on the minimum `i32` paired with −1 for `//` or `%`, and on shifts outside the width. Keep counts and indices as `int`.
- Store and transport `f16` as binary16. Compute like-width half operands in `f32`, so storing a sum requires `f16(a + b)`. Round to nearest with ties to even at the destination precision.
- For new float-to-integer casts, reject non-finite inputs and truncate finite values toward zero before checking range. Diagnose known failures at compile time and trap otherwise.
- Use dense native vectors with 4-byte elements for `[]i32`, `[]u32` and `[]f32`, 8 for `[]u64` and 2 for `[]f16`. Copy live payload bytes in snapshots without per-element reference counting.
- Parse typed JSON directly from decimal tokens at the target precision. Preserve full-range integers, round-trip finite floats and reject non-finite output. Keep dynamic JSON binary64.

**Owner choice for map and set keys** — Prefer treating all same-width NaNs of the new types as one key, including inside composite keys. Use matching hashes and key comparisons for lookup and membership. Both zeros hash alike. Ordinary IEEE equality still makes NaN unequal to itself. Alternatively, reject NaN-bearing keys to avoid a separate equality rule.

## Decision

Adopt the recommended default and the canonical key option. The [numeric rules](../features/numeric.md) define the five independent types, explicit conversions, arithmetic, storage, text and typed JSON. Fixed-width integers use `//` and `%` directly and require conversion to floating point for `/`. Native builds opt into `PINO_NUMERIC` only when used.

For each of `f16` and `f32`, all NaN encodings form one key and both zero signs form one key. Equivalent keys hash alike, including inside composite map keys and set elements. Ordinary IEEE equality still gives `NaN != NaN`, including when comparing fields or vector elements.
