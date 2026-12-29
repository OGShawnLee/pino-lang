# STD::TUI

Build terminal output as strings in pure Pino. The caller decides when to print.

```pino
from STD::TUI import Align, Border, Style, Table, badge, green, panel, progress_bar, sparkline

fn main {
  var table = Table::new(["Job", "Status", "Samples"])
  table:set_aligns([Align::Left, Align::Center, Align::Right])
  table:add_row(["Index", badge("OK", green(), false), sparkline([1.0, 4.0, 2.0, 7.0])])
  table:add_row(["Export", "running"])
  val progress = progress_bar(3, 4, 16, "Export", false)
  println(panel("Jobs", table:render() + "\n" + progress, Border::Rounded, 40, Style::new()))
}
```

## Styles and text

Start with `Style::new()`. Each method returns a copy. For example,
`Style::new():bold():fg(rgb(20, 130, 210)):render("Ready")` resets SGR after the text.
Combine `dim`, `italic`, `underline`, `strike`, `fg` and `bg`. Use named colors
such as `red()` or `bright_blue()`, `Color::Basic(0)` through `Color::Basic(15)`,
`Color::Indexed(0)` through `Color::Indexed(255)`, or `rgb(r, g, b)`.

A nonempty `NO_COLOR` environment variable disables styling. Use `:plain()`
to force plain output for one style. Both modes remove embedded CSI sequences
from the rendered text. `strip_ansi` removes CSI sequences, and `visible_len`
counts the remaining Unicode code points. Wide and combining characters can
occupy a different number of terminal cells.

## Layout and widgets

- `:width(n)` sets a minimum content width. `:align(Align::Center)` positions
  the text within it. `:pad(n)` adds spaces on both sides.
- `panel` expands beyond its requested outer width to fit long lines. To wrap
  first, use `wrap_text(text, width - 4):join("\n")` with an unpadded style.
- Choose `Border::Single`, `Rounded`, `Double`, `Heavy`, `ASCII`, or `None`.
  Set `table:border = Border::ASCII` for ASCII borders. Use single-line cells.
- `join_horizontal(left, right, gap)` and `join_vertical(top, bottom, gap)`
  separate blocks with spaces or blank lines. `rule(title, width, ascii)` draws a divider.
- `progress_bar` takes a bar width excluding its label, brackets and percentage.
  A nonpositive total yields zero percent. A constant sparkline uses the middle level.
- `key_values(pairs, plain)` aligns two-string rows. Missing values appear blank.

## Markdown

`render_markdown(md, width, plain)` renders three heading levels, unordered
and numbered lists, blockquotes, rules, fenced code, bold, italic and inline
code. Fenced lines keep their whitespace and can exceed the requested width.
Plain rendering uses uppercase headings and ASCII rules.
