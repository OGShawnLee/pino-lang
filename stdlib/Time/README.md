# STD::Time

Convert Unix timestamps to Gregorian dates, work with fixed offsets, and
format HTTP response headers. All Unix timestamps use UTC.

```pino
from STD::Time import Duration, parse_rfc3339

fn main {
  val start = parse_rfc3339("2026-12-28T17:00:00-06:00"):unwrap()
  val expires = start:add_duration(Duration::from_mins(20))
  assert expires:format_http_date() == "Mon, 28 Dec 2026 23:20:00 GMT"
  println(expires:format_http_date())
}
```

Use `now_utc()`, `from_unix_ms(ms)` or `from_unix_secs(s)` to create UTC
values. `dt:to_offset(minutes)` preserves the instant. Offsets are positive
east of UTC. `dt:to_unix_ms()` and `dt:diff_ms(other)` account for offsets.
The difference is signed and subtracts the other instant from the receiver.

`parse_rfc3339` returns `Result[DateTime, string]`. Supply a four-digit year,
a date, a T, t or space separator, hours, minutes and seconds, and a Z, z
or signed HH:MM zone. Optional fractions of one to nine digits truncate to
milliseconds. Leap seconds are rejected. `format_rfc3339()` omits fractions
and `format_rfc3339_ms()` always writes three digits. Use validated fields
when creating a `DateTime` directly.

`is_leap_year`, `days_in_month` and `dt:weekday()` use the proleptic
Gregorian calendar. Invalid months have zero days. `days_from_civil` and
`civil_from_days` count days relative to 1970-01-01 in constant time.

Create durations with `Duration::from_ms`, `from_secs`, `from_mins`,
`from_hours` or `from_days`. Use `format_human()` for compact text such as
`2m30s`. Date arithmetic with `add_duration`, `sub_duration` and `add_days`
preserves the offset. Each day lasts 24 hours. Named time zones and daylight
saving transitions are outside this module. Keep arithmetic within the
signed integer millisecond range.
