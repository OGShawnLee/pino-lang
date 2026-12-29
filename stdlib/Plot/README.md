# STD::Plot

A week of temperature readings fits in a small chart. This program draws a bar for each morning and prints the SVG so you can save it or put it in a report.

<!-- check: ok -->
```pino
import STD::Plot

fn main {
  var cfg = Plot::default_config("Morning temperatures")
  cfg:y_label = "Degrees Celsius"
  val days = ["Mon", "Tue", "Wed", "Thu", "Fri"]
  val readings = [-2.0, 1.0, 3.0, 2.0, -1.0]
  println(Plot::bar_chart(days, readings, cfg):unwrap())
}
```

Each reading belongs to the day at the same position in `days`. Monday and Friday fall below freezing, so their bars extend down from zero. The other three bars extend up.

## Choosing a chart

Use `line_chart(series, cfg)` when the order of the observations matters. Each `Series` pairs an `xs` list with a `ys` list of the same length. Plot connects the points in the order you supply them. Use `scatter_chart(series, cfg)` to see the same points without connecting lines.

To compare several weeks side by side, call `grouped_bar_chart(days, groups, cfg)`. Give each week a `BarGroup` with a `name` and one entry in `values` for each day. Both groups and series accept an optional `color`, such as `"#126555"` or `"teal"`.

For a longer record, `histogram(readings, bins, cfg)` counts observations in equal intervals. A reading on a boundary goes into the interval on its right. The last interval also includes the maximum. Choose between 1 and 10,000 bins.

Use `heatmap(row_labels, col_labels, matrix, cfg)` for a rectangular table. The smallest value gets the palest shade and the largest gets the darkest. Equal values share the middle shade when the whole table is constant. Small cells keep their values in SVG tooltips.

For a trend beside a number in a table, `sparkline(readings, 96, 24, "teal")` draws a line without axes or a legend.

## Adapting the output

Charts start at 760 by 440 pixels. Change `cfg:width` and `cfg:height` to fit your page, leaving at least 240 by 200 pixels for a full chart or 3 by 3 for a sparkline. Allow extra room for long labels and series names. Set `cfg:theme = Plot::dark_theme()` for a dark background. You can turn off `show_grid`, `show_legend` or `show_markers` independently.

Every chart returns `Result[string, PlotError]`. The example uses `unwrap()` because the lists are known and paired. When reading a file, handle `Result::Failure(err)` and use `Plot::message(err)` to explain the problem. Empty data, mismatched lengths, invalid dimensions, invalid bin counts and non-finite numbers each have a distinct error.

Pass plain text for labels and titles. Plot escapes XML characters as it writes the SVG. Use named colors or hex codes for paint. External paint references are discarded.
