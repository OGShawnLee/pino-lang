# STD::Search

Build a local index from text and embeddings supplied by your application. This example prints `guide` after saving and restoring the index in memory.

```pino
from STD::Search import HybridIndex, HybridConfig, Metric

fn main {
  var index = HybridIndex::new(2, Metric::Cosine):unwrap()
  val tags = map[string, string] { "lang" -> "en" }
  index:upsert("guide", "How to grow basil", [3.0, 4.0], tags):unwrap()
  index:upsert("recipe", "Making pesto", [1.0, 0.0], tags):unwrap()
  val saved = index:to_json()
  val restored = HybridIndex::from_json(saved):unwrap()
  val hits = restored:search_filtered("basil", [0.6, 0.8], 1, HybridConfig {}, tags):unwrap()
  println(hits[0]:id)
}
```

Use `unwrap()` for known valid data. Handle failures or propagate them with `?` for external inputs.

## Indexes

All three indexes support `len()`, `remove(id)` and `upsert`. An upsert replaces the old document and metadata for a nonempty ID. Removal returns whether the ID existed. Pass `map[string, string]` for empty metadata.

- `BM25Index::new()` uses `k1 = 1.5` and `b = 0.75`. `BM25Index::with_config(BM25Config { k1: 1.2 })` returns a result. Use finite k1 >= 0 and b in [0, 1]. Call `upsert(id, text, metadata)` and `search(query, top_k)`. Search returns hits directly.
- `VectorIndex::new(dims, metric)` returns a result. Call `upsert(id, vec, metadata)` and `search(query_vec, top_k)`. Vectors must have the configured positive dimension and finite components. Search returns a result.
- `HybridIndex` uses both indexes. Use the signatures in the example or omit the final filter with `search(query_text, query_vec, top_k, cfg)`.

Search returns higher scores first, breaking ties by ascending ID bytes. Nonpositive limits yield no hits. Each `search_filtered` takes an extra map of required key/value pairs. An empty filter matches all documents. Filtering precedes ranking and leaves BM25 corpus statistics unchanged.

## Scoring

`tokenize` splits on ASCII punctuation and whitespace, folds ASCII capitals and preserves all non-ASCII bytes. BM25 sums a contribution per matching query token, including repeats, with IDF equal to `ln(1 + (N - df + 0.5) / (df + 0.5))`.

Vector search scans all matching embeddings. `Metric::Cosine` normalizes on insertion and once per query. A zero vector scores zero. `Metric::Dot` uses the raw dot product. `Metric::L2` scores by negative Euclidean distance, with zero for an exact match.

Hybrid search fuses both complete rankings before taking the best K. Use `fuse_rrf(text_hits, vec_hits, cfg, top_k)` for pre-ranked lists. Each ID contributes its first one-based rank per list as `weight / (rrf_k + rank)`. Missing ranks contribute zero. Text metadata takes precedence. Use a nonnegative `rrf_k` (default 60) and finite weights `text_weight` and `vec_weight` (both default 1.0).

## Snapshots

`to_json()` orders documents by ID and metadata by key. It stores dimensions, metric, source text, original vectors and tags. Save the string with `write_file` and pass the contents from `read_file` to `HybridIndex::from_json` to validate the data and rebuild both indexes.
