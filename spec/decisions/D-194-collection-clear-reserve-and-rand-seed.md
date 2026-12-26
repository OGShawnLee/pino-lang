# D-194: Collection clear, reserve and deterministic random sequences

Status: accepted
Feature: spec/stdlib/vector.md, spec/stdlib/map.md, spec/stdlib/set.md, spec/stdlib/builtins.md

## Decision

Vectors, maps and sets expose two mutating methods returning `void`. Both require a mutable place and preserve the values of other aliases.

- `clear()` removes every live item, including both keys and values in a map. Unique collections retain their allocated buffers for reuse. Shared collections can detach to empty storage without copying the items. Later insertions begin a new insertion order.
- `reserve(cap int)` ensures room for at least `cap` total items without changing length, order or contents. It never shrinks storage. A nonpositive argument does nothing. Hash tables account for tombstones and the load threshold when making room.

The global function `rand_seed(seed int)` returns `void` and restarts the generator used by both forms of `rand`. Seed bits are interpreted as an unsigned 64-bit value. Four successive SplitMix64 outputs initialize xoshiro256**. Each `rand()` uses the high 53 bits of the next word divided by 2^53. For positive `limit`, `rand(limit)` rejects words below `2^64 mod limit` and returns the first accepted word modulo `limit`. Nonpositive limits return zero without consuming a word.

## Rationale

Programs can reuse scratch collections across iterations and replay simulations on either engine. Explicit seeding leaves the host's choice of initial randomness intact for programs that never call `rand_seed`.
