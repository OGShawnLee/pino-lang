# D-192 — Byte values and UTF-8 access

Status: accepted
Owner approval: 2026-12-24
Feature: spec/features/types.md, spec/stdlib/builtins.md, spec/stdlib/string.md

## Decision

`byte` is a pointer-free unsigned eight-bit integer with range 0 through 255, size and alignment one byte, and zero value 0. Native `[]byte` vectors hold contiguous `uint8_t` elements and support the full vector API and iteration.

`byte(x)` keeps the low eight bits of an `int` or `rune`. Literal conversions such as `byte('a')` fold to constants. `int(b)` and `rune(b)` preserve the unsigned value. `str(b)` uses decimal digits and `type(b)` returns `"byte"`.

Two bytes support `==`, `!=`, `<`, `<=`, `>` and `>=`. Addition, subtraction and multiplication wrap modulo 256. Floor division and remainder produce bytes and panic on zero divisors (TYPE-E4). Mixing bytes with other arithmetic types requires explicit conversion.

`s:byte_len` and `s:byte_at(i)` read the UTF-8 length and a zero-based byte in constant time. An invalid offset panics with `Byte index <i> is out of range for a string of byte length <len>.` The compiler may omit the check when it proves the offset valid. `s:bytes()` copies the UTF-8 bytes into an independent vector. Rune indexing and iteration retain their existing semantics.
