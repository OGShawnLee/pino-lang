# Set methods

Status: [Conformance results](../../conformance/STATUS.md)

Members are called on a set with `:`, for example `s:len` for a property and `s:add(x)` for a method. Set creation is in `spec/features/sets.md`. The API follows the owner's choice recorded in `spec/decisions/D-175-set-library-api.md`.

## Signatures

| Member | Signature | Returns |
| :--- | :--- | :--- |
| `len` / `length` | property | `int`, the number of elements |
| `add(element)` | `mut fn (T)` | `void` |
| `remove(element)` | `mut fn (T)` | `void` |
| `any(fn)` | `fn (fn (T) -> bool)` | `bool` |
| `all(fn)` | `fn (fn (T) -> bool)` | `bool` |
| `each(fn)` | `fn (fn (T))` | `void` |
| `x in s` / `x not in s` | operators | `bool` |
| `clear()` | `mut fn ()` | `void` |
| `reserve(cap)` | `mut fn (int)` | `void` |

## Rules
- SETLIB-1: `s:len` returns the number of elements of `s`. `s:length` is an alias of `s:len`. [src: spec/decisions/D-175-set-library-api.md]
- SETLIB-3: `s:add(x)` requires `s` to be a mutable place, adds the element `x` of type `T` to `s` and returns `void`; adding an element that is already in `s` leaves `s` unchanged, because a set holds unique elements (SET-1). [src: spec/decisions/D-175-set-library-api.md; spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- SETLIB-4: `s:remove(x)` requires `s` to be a mutable place, removes the element `x` from `s` and returns `void`. `s:remove(x)` for an element `x` that is not in `s` silently does nothing and returns `void`, leaving `s` unchanged. [src: spec/decisions/D-175-set-library-api.md; spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- SETLIB-5: `s:any(f)` visits the elements of `s` in insertion order, returning true when `f` returns true for at least one element and false otherwise, where `f` takes one parameter of the element type. [src: spec/decisions/D-175-set-library-api.md]
- SETLIB-6: `s:all(f)` visits the elements of `s` in insertion order, returning true when `f` returns true for every element and false otherwise, where `f` takes one parameter of the element type. [src: spec/decisions/D-175-set-library-api.md]
- SETLIB-7: `s:each(f)` calls `f`, which takes one parameter of the element type, once with every element of `s` in insertion order (removing an element and inserting it again puts it at the end) and returns `void`. [src: spec/decisions/D-175-set-library-api.md]
- SETLIB-8: `x in s` is true exactly when `x` is an element of `s`, and `x not in s` is its negation. [src: spec/decisions/D-175-set-library-api.md; spec/decisions/D-141-assignment-and-relational-precedence.md]
- SETLIB-10: `s:clear()` requires a mutable place, drops all live elements, sets the length to zero and returns `void`. A unique set retains its entry and hash buffers. A shared set detaches without changing other aliases. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]
- SETLIB-11: `s:reserve(cap)` requires a mutable place and ensures capacity for at least `cap` total entries without shrinking or changing contents, order, length or other aliases. It returns `void`. A nonpositive `cap` does nothing. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]

## Examples
Conformance cases: `conformance/stdlib-set/`.

## Open questions
None.
