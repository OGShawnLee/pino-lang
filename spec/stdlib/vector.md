# Vector methods

Status: [Conformance results](../../conformance/STATUS.md)

Members are called on a vector with `:`, for example `v:len` for a property and `v:push(x)` for a method. Callbacks may take `(item)` or `(item, index)` and may use the implicit `it` (FN-16). Vector creation and indexing are in `spec/features/vectors.md`.

## Signatures

| Member | Signature | Returns |
| :--- | :--- | :--- |
| `len` / `length` | property | `int`, the number of elements |
| `cap` / `capacity` | property | `int`, the allocated capacity |
| `push(item)` / `add(item)` | `mut fn (T)` | `void` |
| `pop()` | `mut fn ()` | `Option[T]` (`Option::Some(last)` or `Option::None` when empty) |
| `swap(i, j)` | `mut fn (int, int)` | `void` |
| `each(fn)` | `fn (fn (T))` or `fn (fn (T, int))` | `void` |
| `map(fn)` | `fn (fn (T) -> R)` or `fn (fn (T, int) -> R)` | a new vector of the results |
| `filter(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | a new vector of the matching elements |
| `find(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | `Option[T]` (`Option::Some(first)` or `Option::None`) |
| `find_index(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | `int`, the index of the first match, or `-1` |
| `any(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | `bool` |
| `all(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | `bool` |
| `count(fn)` | `fn (fn (T) -> bool)` or `fn (fn (T, int) -> bool)` | `int` |
| `join(separator)` | `fn (string)` | `string` |
| `clear()` | `mut fn ()` | `void` |
| `reserve(cap)` | `mut fn (int)` | `void` |

## Rules
- VECLIB-1: `v:len` returns the number of elements of `v`. `v:length` is an alias of `v:len`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-3: `v:cap` returns the allocated capacity of `v`. `v:capacity` is an alias of `v:cap`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; DataStructureTests.TestVectorCapacityInitialization]
- VECLIB-5: `v:push(x)` and its alias `v:add(x)` require `v` to be a mutable place and append `x` to the end of `v` in place. Both return `void` (like `set:add`), so chaining calls such as `v:push(a):push(b)` is rejected (VECLIB-E1). [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- VECLIB-8: `v:pop()` requires `v` to be a mutable place, removes the last element `x` of `v` and returns `Option::Some(x)`. `v:pop()` on an empty vector returns `Option::None`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; spec/decisions/D-013-null-primitive-versus-option.md; spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- VECLIB-10: `v:each(fn)` calls `fn` with each element in index order. A callback of `each` may take the index as a second parameter, `fn(item, index)`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; StdlibTests.TestStringSplit]
- VECLIB-12: `v:map(fn)` returns a new vector of the results of `fn` applied to each element in index order, and leaves `v` unchanged. A callback of `map` may take the index as a second parameter, `fn(item, index)`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-14: `v:filter(fn)` returns a new vector of the elements for which `fn` is true, in their original order, and leaves `v` unchanged. A callback of `filter` may take the index as a second parameter, `fn(item, index)`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; StdlibTests.TestShorthandLambdaItResolution]
- VECLIB-16: `v:find(fn)` returns `Option::Some(x)` for the first element `x` for which `fn` is true. `v:find(fn)` returns `Option::None` when no element satisfies `fn`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"; spec/decisions/D-013-null-primitive-versus-option.md]
- VECLIB-18: `v:find_index(fn)` returns the zero-based index of the first element for which `fn` is true. `v:find_index(fn)` returns `-1` when no element satisfies `fn`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-20: `v:any(fn)` is true when at least one element satisfies `fn`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-21: `v:all(fn)` is true when every element satisfies `fn`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-22: `v:count(fn)` returns the number of elements that satisfy `fn`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-23: The callbacks of `find`, `find_index`, `any`, `all` and `count` may take the index as a second parameter, `fn(item, index)`. The callback of `count` may be written with the implicit `it`, as in `v:count(it % 2 == 0)`. [src: LANGUAGE_REFERENCE.md §10 "Vector Methods"]
- VECLIB-25: `v:join(sep)` returns the elements converted to strings and joined with `sep`, and returns the empty string for an empty vector. [src: DataStructureTests.TestVectorJoinMethod]
- VECLIB-26: `v:swap(i, j)` requires `v` to be a mutable place, exchanges the elements at zero-based indexes `i` and `j`, and returns `void`. `v:swap(i, i)` is a no-op when `i` is in range (`0 <= i < v:len`). [src: spec/decisions/D-184-disjoint-mut-slots.md]
- VECLIB-28: `v:clear()` requires a mutable place, drops all live elements, sets the length to zero and returns `void`. A unique vector retains its backing capacity. A shared vector detaches without changing other aliases. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]
- VECLIB-29: `v:reserve(cap)` requires a mutable place and ensures capacity for at least `cap` total entries without shrinking or changing contents, order, length or other aliases. It returns `void`. A nonpositive `cap` does nothing. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]

## Errors
- VECLIB-E1: Chaining `v:push(a):push(b)` or using the result of `v:push(x)` or `v:add(x)` as a value is rejected by the checker because both return `void`. [src: spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- VECLIB-E2: `v:swap(i, j)` bounds-checks both `i` and `j` first and panics at run time per VEC-E4 if either index is out of range, even when `i == j` (such as `v:swap(99, 99)`). [src: spec/decisions/D-184-disjoint-mut-slots.md]

## Examples
Conformance cases: `conformance/stdlib-vector/`.

## Open questions
None. (A line break before `[` ends the expression, so a statement may start with a vector literal; see `VEC-17` and `D-058`.)
