# Fixed-width numbers (Daedalus)

Status: [D-208 accepted](../decisions/D-208-fixed-width-numbers.md)

## Syntax
Grammar productions: see `primitive_type` and `call_expr` in [the grammar](../grammar.ebnf).
Write the destination type as a constructor, as in `val sample = f16(0.1)`.

## Rules
- NUM-1: `i32` (signed 32-bit two's complement), `u32` and `u64` (unsigned integers of the indicated widths), `f32` (IEEE binary32) and `f16` (IEEE binary16) are distinct, zero-initialized, pointer-free primitive values copied by value, each with its lowercase spelling as its `type` name. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-2: Decimal literals retain their `int` or `float` type except that the builtin `u64` accepts a direct, optionally parenthesized decimal integer magnitude through `18446744073709551615` exactly, ignoring digit separators and leading zeros. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-3: Explicit integer casts among `byte`, `int`, `i32`, `u32` and `u64` reduce the mathematical value modulo two raised to the destination width, interpreting signed results as two's complement. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-4: Converting an integer or floating value to `float`, `f32` or `f16` when the source or destination is one of the five types in NUM-1 rounds directly to the destination precision (nearest, ties to even), with gradual underflow, signed zero, signed infinity on overflow, preserved infinity signs and a positive quiet NaN for converted NaNs, while same-type casts preserve all bits. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-5: Casts from `float`, `f32` or `f16` to a fixed-width integer and from `f32` or `f16` to `int` truncate finite values toward zero before checking the destination range (so `u32(-0.5)` is zero). [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-6: Like fixed-width integers compare in their signed or unsigned domain, wrap `+`, `-`, `*` and signed unary negation at operand width, and return the operand type for floor division `//` and modulo `%` with the divisor's sign (TYPE-14). [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-7: Fixed-width integer `&`, `|`, `^`, `~`, `<<` and `>>` preserve the data operand type and follow TYPE-27 precedence, with left shifts discarding high bits and filling with zeros and right shifts sign-filling only for `i32`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-8: Unary minus and like-type binary `+`, `-`, `*`, `/`, `//` and `%` on `f32` or `f16` produce `f32`, expanding half operands first and rounding each binary32 step independently to nearest with ties to even, preserving subnormals and IEEE exceptional results except for NUM-E5. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-9: Floating `//` floors the rounded binary32 quotient and `%` computes the truncating remainder of the binary32 inputs, adds the divisor once in binary32 if the nonzero remainder has the opposite sign, and gives a zero remainder the divisor's sign. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-10: Ordinary `f16` and `f32` comparisons return `bool` under IEEE rules (both zeros equal, ordered comparisons and `==` false for NaN, `NaN != NaN` true), including element comparisons in structural equality and vector membership even for shared storage. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-11: Map and set insertion, lookup, membership and key matching in collection equality recursively treat all same-width `f16` or `f32` NaNs as one key and both zero signs as one key with identical hashes within each class, leaving ordinary map value comparisons under NUM-10. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-12: `str`, printing and interpolation render fixed-width integers in exact decimal and finite `f32` and `f16` with the shortest decimal digits that round-trip at source precision (at most nine and five significant digits respectively), choosing the nearest candidate and an even last digit on ties. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-13: Following TYPE-20, the shortest decimal's scientific exponent selects fixed form from -4 through 16 (whole values end in `.0`) and uppercase `E` with explicit sign and two exponent digits otherwise, with special spellings `0.0`, `-0.0`, `NaN`, `Infinity` and `-Infinity`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-14: Native vectors store contiguous elements of four bytes for `[]i32`, `[]u32` and `[]f32`, eight for `[]u64` and two for `[]f16` (raw binary16 bits), and snapshots transfer these scalars and copy only live vector payload bytes without per-element reference counting, preserving observable capacity locally (CONC-6 and CONC-7). [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-15: Typed `@@JSON` decoding (JSON-12) reads fixed-width integers directly from in-range decimal integer tokens without fractions or exponents, rejecting any minus sign for unsigned destinations, including `-0`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-16: Typed `f16` and `f32` decoding rounds the exact JSON number token directly to target precision with ties to even, accepting signed underflow and rejecting overflow to infinity, while dynamic `JSON::Number` retains binary64. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-17: Typed JSON encoding uses NUM-12 and NUM-13 for finite values including all 20 digits of the maximum `u64`, rejects non-finite output under JSON-E5 and retains numeric zero under `omit_empty`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-18: Native builds opt into numeric runtime helpers with `PINO_NUMERIC` only when needed, so unused support adds zero bytes of code or data, no imports and no initialization. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-19: Compound assignments evaluate the target path once left-to-right and require the operator result to match the target type, so a half sum must be stored explicitly as `h = f16(h + k)`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-20: The constructors `i32(x)`, `u32(x)`, `u64(x)`, `f32(x)` and `f16(x)` accept one numeric argument under NUM-2 through NUM-5, with no new overloads for `abs`, `min`, `max`, transcendental or random functions. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]

## Errors
- NUM-E1: Except for the results and count operands specified above, the checker requires exact type matches and rejects literal suffixes, contextual literal typing and implicit conversions involving these types in bindings, calls, returns, branch joins, generic substitutions, collections, patterns, comparisons and arithmetic, including `u32(1) + 1`, `i32(1) == u32(1)` and half `h += k`. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E2: Decimal magnitudes above the NUM-2 bound or outside the ordinary signed range in any other expression are rejected, preserving `-9223372036854775808` and the existing binary and hexadecimal bit patterns. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E3: A non-finite input or out-of-range truncated result in NUM-5 is a compile-time error for a known constant and otherwise panics with exit code 101. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E4: The checker rejects unsigned unary minus, `/` on fixed-width integers (convert both operands to floating point first), direct floating-to-`byte` casts and casts between these types and `bool`, `rune` or `string` (text rendering uses `str`). [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E5: For supported `/`, `//` and `%`, either sign of zero as divisor is a checker error under TYPE-E1 when constant (including primitive casts, wrapping and underflow) and otherwise panics with exit code 101 and a message containing "divide by zero" under TYPE-E4. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E6: Both `i32(-2147483648) // i32(-1)` and `i32(-2147483648) % i32(-1)` panic with exit code 101 for that operand pair. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E7: Lengths, indices, capacities, range endpoints, iteration and repeat counts and shift counts require `int`, and a negative shift count or one at least the left operand width (32 or 64) panics before shifting even for literal counts and compound shifts. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]
- NUM-E8: Invalid numeric tokens and out-of-range typed JSON inputs fail decoding under JSON-E4 without wrapping. [src: spec/decisions/D-208-fixed-width-numbers.md] [no-case: native feature outside the frozen C# suite]

## Examples
```pino
val mask = u64(18446744073709551615)
val high = u32(mask >> 32)  # 4294967295
val signed = i32(high)      # -1
val half = f16(0.1)
val sum = half + half       # f32
val stored = f16(sum)
```

## Open questions
None.
