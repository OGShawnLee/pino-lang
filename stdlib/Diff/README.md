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

`diff_lines` trims shared prefix/suffix lines and uses Myers' shortest edit script algorithm with a default edit-distance trace budget of `1024` (about 4 MiB worst-case trace). For larger changes it falls back to a linear-space delete-then-insert script that remains valid for `apply_unified`. Use `diff_lines_limited(old_text, new_text, max_distance)` to select a custom trace budget.

Each `Edit` holds an `Op` (Equal, Delete or Insert) and the original line including its LF when present. CR bytes are preserved. Empty input has zero lines. A final unterminated line uses the standard missing-newline marker in the patch.

Pass `3` for conventional context or `0` for changes only. Touching and overlapping windows share a hunk. Identical inputs produce an empty patch.

`apply_unified` returns `Result[string, string]`. It accepts optional file headers and omitted unit counts, checks both hunk positions and counts, and requires exact context and deletion matches. An empty patch returns the original text.
