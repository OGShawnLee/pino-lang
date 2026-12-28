# CSV

Read and write UTF-8 CSV with quoted fields, doubled quotes, embedded line breaks and empty fields.

```pino
from STD::CSV import parse_records, CSVOptions, CSVReader, stringify

fn main {
  val records = parse_records("name,id\r\n\"Doe, Jane\",17"):unwrap()
  println(records[0]["name"])
  var reader = CSVReader { src: "a;b\nc;d", opts: CSVOptions { delimiter: ";" } }
  for {
    val row = reader:next_row():unwrap()
    if row:len == 0 { break }
    println(stringify([row]))
  }
}
```

- `parse` and `parse_with` return all rows, including any header. They accept CRLF and LF. A blank line represents one empty field. A final record terminator adds no extra row.
- `CSVReader:next_row()` scans the input string incrementally. An empty row signals EOF. Stop on a parse error.
- `parse_records` and `parse_records_with` use the first row as column names and reject missing, blank or duplicate names and mismatched row lengths. Record conversion requires `has_header` (true by default).
- `stringify` and `stringify_with` separate rows with CRLF and quote fields as needed. Supply at least one field per row.

`CSVOptions` defaults to comma and preserves spaces. Set `trim_spaces` to trim unquoted values and spaces around quoted fields. A delimiter must be one character other than double quote, CR or LF. Invalid options produce a parse error or an empty string from the writer.
