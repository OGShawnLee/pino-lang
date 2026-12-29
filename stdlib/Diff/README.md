# STD::Diff

Generate and apply a single-file unified patch.

```pino
from STD::Diff import diff_lines, stats, unified, apply_unified

fn main {
  val before = "one\ntwo\n"
  val after = "one\nthree\n"
  val changes = stats(diff_lines(before, after))
  println(changes:added, changes:removed, changes:unchanged)
  val patch = unified("a/list", "b/list", before, after, 3)
  println(patch)
  assert apply_unified(before, patch):unwrap() == after
}
```

`diff_lines` uses Myers' shortest edit script algorithm. For N total lines and edit distance D, the search takes O(N(D + 1)) time and stores O(D²) frontier entries for backtracking.

Each `Edit` holds an `Op` (Equal, Delete or Insert) and the original line including its LF when present. CR bytes are preserved. Empty input has zero lines. A final unterminated line uses the standard missing-newline marker in the patch.

Pass `3` for conventional context or `0` for changes only. Touching and overlapping windows share a hunk. Identical inputs produce an empty patch.

`apply_unified` returns `Result[string, string]`. It accepts optional file headers and omitted unit counts, checks both hunk positions and counts, and requires exact context and deletion matches. An empty patch returns the original text.
