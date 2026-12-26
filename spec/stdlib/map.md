# Map methods

Status: [Conformance results](../../conformance/STATUS.md)

Members are called on a map with `:`, for example `m:len` for a property and `m:remove(k)` for a method. Map creation, lookup and assignment are in `spec/features/maps.md`.

## Signatures

| Member | Signature | Returns |
| :--- | :--- | :--- |
| `len` / `length` | property | `int`, the number of entries |
| `keys()` | `fn ()` | `[]K`, a new vector of the keys in insertion order |
| `values()` | `fn ()` | `[]V`, a new vector of the values in insertion order |
| `remove(key)` | `mut fn (K)` | `Option[V]` (`Option::Some(v)` or `Option::None` when absent) |
| `clear()` | `mut fn ()` | `void` |
| `reserve(cap)` | `mut fn (int)` | `void` |

## Rules
- MAPLIB-1: `m:len` returns the number of entries of `m`. `m:length` is an alias of `m:len`. [src: LANGUAGE_REFERENCE.md §10 "Map Methods"; StdlibTests.TestMapLength]
- MAPLIB-3: `m:keys()` returns a new vector containing every key of `m` in insertion order (assigning to an existing key keeps its position; removing a key and inserting it again puts it at the end). [src: LANGUAGE_REFERENCE.md §10 "Map Methods"; StdlibTests.TestMapKeys; spec/decisions/D-004-map-iteration.md]
- MAPLIB-4: `m:values()` returns a new vector containing every value of `m` in insertion order. The vector returned by `m:values()` is in the order of the keys returned by `m:keys()`, so element `i` of one belongs to element `i` of the other. [src: LANGUAGE_REFERENCE.md §10 "Map Methods"; DataStructureTests.TestMapEvaluatorRuntimeBehavior; spec/decisions/D-004-map-iteration.md]
- MAPLIB-6: `m:remove(k)` requires `m` to be a mutable place, removes the entry for `k` from `m` and returns `Option::Some(v)` with the value `v` it had. `m:remove(k)` returns `Option::None` and leaves `m` unchanged when `k` is not in `m`. [src: LANGUAGE_REFERENCE.md §10 "Map Methods"; StdlibTests.TestMapRemove; spec/decisions/D-013-null-primitive-versus-option.md; spec/decisions/D-181-vector-push-void-and-stdlib-mutation.md]
- MAPLIB-8: `m:clear()` requires a mutable place, drops all live keys and values, sets the length to zero and returns `void`. A unique map retains its entry and hash buffers. A shared map detaches without changing other aliases. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]
- MAPLIB-9: `m:reserve(cap)` requires a mutable place and ensures capacity for at least `cap` total entries without shrinking or changing contents, order, length or other aliases. It returns `void`. A nonpositive `cap` does nothing. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]

## Examples
Conformance cases: `conformance/stdlib-map/`.

## Open questions
None.
