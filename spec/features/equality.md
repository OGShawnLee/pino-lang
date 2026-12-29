# Equality

Status: [Conformance results](../../conformance/STATUS.md)

## Syntax
Grammar productions: see `spec/grammar.ebnf` section `eq`.
`==` and `!=` compare values structurally. The reference-identity operators `===` and `!==` are removed from the language (`D-178`).

## Rules
- EQ-1: `==` on two primitive values (TYPE-1, NUM-10) is `true` when the values are equal. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"; ArithmeticTests.TestBooleanLogic; ArithmeticTests.TestRuneComparisons]
- EQ-2: `a != b` is the negation of `a == b`. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"]
- EQ-3: `==` on two vectors is `true` when they have the same length and every pair of elements at the same index is equal under `==`. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"]
- EQ-4: `==` on two maps is `true` when they have the same number of entries and every key of one maps to an equal value in the other. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"]
- EQ-5: `==` on two struct instances of the same struct is `true` when all their fields are equal under `==`. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"]
- EQ-6: Two union values compare equal (`==`) exactly when they have the same variant and, if present, equal payloads under `==`. `!=` is the negation. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"; ArithmeticTests.TestUnionEquality; ArithmeticTests.TestUnionEqualityWithValues; LANGUAGE_REFERENCE.md §7 "Equality"]
- EQ-7: Two enum values compare equal (`==`) exactly when they are the same member of the same enum. `!=` is the negation. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"; ArithmeticTests.TestEnumEquality; DataStructureTests.TestEnumComparisonAndEvaluation]
- EQ-8: `==` on two `regex` values is `true` when their pattern strings are equal. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"]
- EQ-9: The comparison of EQ-3 to EQ-6 recurses into nested elements, fields and union payloads, so vectors of vectors, structs holding vectors and unions containing unions are compared by content. [src: LANGUAGE_REFERENCE.md §3 "Structural Equality vs. Reference Identity Operators"; LANGUAGE_REFERENCE.md §7 "Equality"]
- EQ-13: Because structs, vectors, maps, sets, and unions have value semantics (D-177), `val b = a` produces a logically independent value that compares equal to `a` whenever `a == a` holds (see NUM-10 for NaN and NUM-11 for keys). [src: spec/decisions/D-208-fixed-width-numbers.md; spec/decisions/D-177-value-semantics-cow-and-mut.md; spec/decisions/D-178-remove-identity-operators.md]
- EQ-14: `==` on two pools of the same element type is `true` when they have the same live slots (index and generation) and equal values under `==` in each slot. [src: spec/decisions/D-185-pool-and-handle.md]

## Errors
- EQ-E1: Using `===` or `!==` is rejected as a parse error because reference-identity operators are removed from the language (only `==` and `!=` remain). [src: spec/decisions/D-178-remove-identity-operators.md]

## Examples
Conformance cases: `conformance/equality/`.

## Open questions
None.
