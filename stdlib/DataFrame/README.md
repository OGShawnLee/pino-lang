# STD::DataFrame

Store integer, float, string and boolean columns in a table. This example filters orders and sums the remaining amounts by city.

```pino
from STD::DataFrame import DataFrame, Column, from_csv, filter_rows, group_by_agg, render

fn large_order(df DataFrame, i int) bool {
  match df:columns[1]:col {
    when Column::Ints(xs) { return xs[i] >= 10 }
    else { return false }
  }
}

fn main {
  val df = from_csv("city,amount\nLima,12\nOslo,5\nLima,13\nOslo,14"):unwrap()
  val orders = filter_rows(df, large_order)
  val totals = group_by_agg(orders, "city", "amount", "sum"):unwrap()
  println(render(totals, 10))
}
```

## Build and inspect a frame

`empty()` starts a table. `from_columns` accepts a vector of `NamedColumn { name: name, col: col }` values. Use `Column::Ints`, `Column::Floats`, `Column::Strings` or `Column::Bools` around a typed vector. Names must be unique and nonblank and all columns must have equal lengths. Use `height`, `width`, `column_names` and `column(df, name)` to inspect a frame.

`from_csv(text)` uses STD::CSV and treats the first record as the header. It tries integers, floats, lowercase true/false and finally strings for each whole column. An empty field or a header without data yields a string column. `to_csv(df)` writes a header and CRLF-separated records. CSV carries no schema, so numeric-looking strings may change type on import and inferred numbers lose leading zeros. `render(df, max_rows)` displays an aligned preview and escapes embedded line breaks and tabs.

## Transform rows and columns

- `select(df, names)` follows the requested order. `drop(df, names)` retains the original order. `with_column(df, name, col)` replaces an existing column in place in the returned schema or appends a new one.
- `head(df, n)`, `tail(df, n)` and `slice(df, start, count)` clamp to available rows. Indexing starts at zero. Negative counts give no rows.
- `filter_rows(df, keep)` calls the predicate with the original frame and each row index. `sort_by(df, name, ascending)` is stable and orders false before true in ascending order.
- `group_by_agg(df, key, value, op)` groups integer or string keys by first appearance. The result contains the key and an operation-named column (with suffix `_value` on collision). `count` counts rows as integers. `sum`, `mean`, `min` and `max` take numeric values and return floats.
- `inner_join(left, right, key)` and `left_join(left, right, key)` require matching integer or string keys. Each left row expands to all matching right rows in input order. Repeated names gain a `_right` suffix. If any left row lacks a match, the added right columns become strings with empty fields for missing values. There is no distinct null value.
- `describe(df)` returns a vector of descriptions with `name` and `stats` for each numeric column. The latter is an STD::Stats summary and requires at least one observation.

Grouping takes expected linear time. Hash joins take expected linear time in the two inputs plus the output for a fixed schema. Constructors, column lookup, schema changes, sorting, aggregation, joins and descriptions return results. Handle failures or propagate with `?` for data from external sources.
