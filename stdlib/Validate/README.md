# STD::Validate

Collect field errors in rule order and use the JSON body for an HTTP 422 response.

```pino
from STD::Validate import Validator

fn main {
  var form = Validator::new()
  form:required("name", "Ada")
  form:email("email", "ada@example.org")
  var shipping = Validator::new()
  shipping:matches("zip", "123", "^[0-9]{5}\\z", "zip", "Enter five digits.")
  form:nested("shipping", shipping)
  if not form:ok() { println(form:to_json()) }
}
```

This produces one error with field `shipping.zip`, code `zip` and message
`Enter five digits.`. Each call appends a failure only when its predicate
fails. `errors()` returns the accumulated list. `finish()` returns
`Result[void, []FieldError]`. `to_json()` always returns an object with
an `errors` array, including when it is empty.

Pass a field path and value first. Built-in codes match the method names.

- `required` rejects blank strings. `min_len`, `max_len` and `len_between`
  count characters. `prefix` and `suffix` check literal strings.
- `range_int`, `range_float` and length ranges include both bounds.
  `positive` accepts integers above zero. `one_of` takes a list of strings.
  Pass a typed list variable to `non_empty_list` for any element type.
- `email` checks common ASCII addresses with a dotted domain. `url`
  accepts HTTP and HTTPS with DNS names, localhost or IPv4 and an optional
  port from 1 to 65535. These checks do not resolve hosts.
- `uuid` accepts the canonical hexadecimal 8-4-4-4-12 shape. `ascii_alnum`
  accepts ASCII letters, digits, underscores and hyphens.
- `matches` uses the prelude regex search. Anchor patterns for whole fields.
  `check(field, condition, code, message)` handles custom predicates.

Use dotted field names directly, merge a separate validator with `nested`,
or start an independent validator with `with_prefix("shipping")`.
A prefixed validator keeps its own errors.
