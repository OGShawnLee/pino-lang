# D-191 ? Global numeric builtins

Status: accepted
Owner approval: 2026-12-24
Feature: spec/stdlib/builtins.md

## Decision

Expose eleven global functions without imports. Evaluate arguments once in source order. All are pure, allocate no Pino objects and never panic. Floating-point domain errors follow the platform math library, including NaN and infinity. Widening follows D-172.

`sqrt` computes the square root, `floor` and `ceil` round down and up, `pow(x, y)` raises x to y, `sin` and `cos` take radians and `log` is the natural logarithm. Each accepts float operands with int widening and returns float. These pure operations use platform floating-point math without panicking.

`round(x)` accepts float with int widening and returns the nearest integral float, rounding halfway cases away from zero.

`abs(x)` preserves the numeric type and returns the magnitude. The minimum signed int wraps to itself.

`min(a, b)` and `max(a, b)` return the lesser and greater numeric value respectively. Two ints produce int. Otherwise int operands widen to float and the result is float.

## Rationale

Direct scalar operations let both engines use their native math implementations. They preserve ownership and vector bounds facts in hot loops such as the n-body simulation.
