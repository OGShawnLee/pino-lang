# STD::URL

Parse an absolute URI and resolve a reference against it.

```pino
from STD::URL import parse

fn main {
  val base = parse("https://Example.org/docs/api/"):unwrap()
  val page = base:resolve("../search?tag=lang#results"):unwrap()
  var q = page:query_params()
  q:append("tag", "web dev")
  println(page:with_query(q):to_string())
}
```

This prints `https://example.org/docs/search?tag=lang&tag=web%20dev#results`.

- `parse` and `URL:resolve` return `Result[URL, string]`. Use percent escapes for non-ASCII bytes. Scheme and host are lowercase. IPv6 hosts retain their brackets. A port of zero means absent. Explicit ports must be 1 through 65535.
- `to_string` retains escaped components and empty delimiters. `origin` returns the scheme, host and explicit port without credentials, or an empty string for a hostless URI.
- Parsing preserves dot segments. Resolution applies `normalize_path` to merged or replacement paths per RFC 3986 section 5.2. Encoded dots and slashes stay encoded.
- `parse_query` accepts an optional leading question mark. Like `query_params`, it returns ordered `QueryParams`. A plus decodes to a space, a bare key has an empty value, and empty fields are ignored. Standalone malformed escapes leave the field undecoded after plus conversion.
- `get` returns the first value as an option. `has` tests presence and `get_all` returns all values in order. On a mutable value, `append` adds a pair, `set` replaces the first and removes duplicates, and `remove` removes all matches. `encode` uses percent escapes. `with_query` returns a copy and removes the query when given no pairs.
