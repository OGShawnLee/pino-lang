# D-204: Bitwise operators and binary TCP

Status: accepted
Raised by: 197
Owner approval: 2026-12-27
Feature: spec/features/types.md, spec/stdlib/net.md

## Question

How can a program manipulate packed fields and exchange arbitrary bytes over TCP?

## Evidence

TYPE-2 and TYPE-23 define integer widths. D-195 defines opaque streams and D-197 defines byte-oriented TCP I/O.

## Options

Implicit promotion changes the width of a byte complement. Keeping the operand width gives masks and shifts predictable results. Explicit byte methods can reuse the existing TCP contract.

## Decision

### Bitwise expressions

Operate on 64-bit two's-complement `int` or unsigned 8-bit `byte` (0 through 255). AND (`&`), OR (`|`) and XOR (`^`) require two operands of the same type. Complement (`~`) flips every bit. Results keep the operand type. There is no implicit widening between `byte` and `int`.

A shift takes an `int` count and preserves the left operand's type. Panic before shifting if the count is negative or at least the left operand's width. Left shift discards high bits and fills with zeros. Right shift replicates the sign bit for `int` and fills with zeros for `byte`. Thus `-3 >> 1` is `-2` and `byte(128) << 1` is `byte(0)`. C99 lowering must check bounds first and use unsigned bit operations with explicit sign fill to avoid undefined or implementation-defined signed shifts.

Precedence from tightest to loosest:

| Level | Operators | Grouping |
| --- | --- | --- |
| Postfix | Calls, indexing, member access | Left |
| Prefix | `~`, `-`, `not` | Right |
| Multiplicative | `*`, `/`, `//`, `%`, `<<`, `>>`, `&` | Left |
| Additive | `+`, `-`, `\|`, `^` | Left |
| Relational | `<`, `<=`, `>`, `>=`, `in`, `not in` | Left |
| Equality | `==`, `!=`, `is`, `is not` | Left |
| Boolean AND | `and` | Left |
| Boolean OR | `or` | Left |
| Assignment | Existing assignments plus `&=`, `\|=`, `^=`, `<<=`, `>>=` | Right |

Thus `a & b == 0` means `(a & b) == 0`. Boolean keywords retain their semantics. Compound assignments apply the corresponding binary operation and store its result, evaluating the target path once as in VAR-4.

### Binary TCP

```pino
TCPStream:read_bytes(max int) Result[[]byte, IOError]
TCPStream:write_bytes(data []byte) Result[void, IOError]
```

Both methods preserve every byte from `0x00` through `0xFF` without UTF-8 validation or transcoding. Reads reject limits outside 1 through 1048576 (1 MiB) with an I/O error. A successful read returns one through `max` bytes, or an empty vector only at orderly EOF. Writes send all bytes on success. Empty writes succeed immediately and failed writes may have sent a prefix.

D-195 and D-197 apply unchanged, including shared resource lifetime, host network denial, one 30-second deadline per call and the errors in NET-E2.
