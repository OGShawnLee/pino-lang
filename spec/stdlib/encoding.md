# Encoding, UUID v4 and ISO-8601 UTC DateTime

These signatures describe the 0.6 native runtime contract for compiler integration.

## Signatures

```pino
base64_encode(data []byte) string
base64_decode(text string) Result[[]byte, IOError]
hex_encode(data []byte) string
hex_decode(text string) Result[[]byte, IOError]
sha256(data []byte) string
sha256_str(text string) string
url_encode(text string) string
url_decode(text string) Result[string, IOError]
uuid_v4() string
format_iso8601(unix_ms int) string
parse_iso8601(text string) Result[int, IOError]
```

## Rules

- ENC-1: `base64_encode` uses the standard Base64 alphabet with `+` and `/`, required trailing `=` padding and no line breaks. [src: ticket 173, RFC 4648 sections 3 and 4, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-2: `base64_decode` accepts canonical standard Base64 and returns the original bytes. [src: ticket 173, RFC 4648 sections 3 and 4, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-3: `hex_encode` emits two lowercase hexadecimal digits per byte, and `hex_decode` accepts either case. [src: ticket 173, RFC 4648 section 8, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-4: Both encoders and both decoders accept empty input and return empty output. [src: ticket 173, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-5: `sha256` hashes the supplied bytes and `sha256_str` hashes the exact string bytes including any NUL, each returning 64 lowercase hexadecimal digits. [src: ticket 173, FIPS 180-4 section 6.2, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-6: `url_encode` applies RFC 3986 percent-encoding, keeping unreserved ASCII bytes (`A-Z`, `a-z`, `0-9`, `-`, `_`, `.`, `~`) verbatim and encoding every other byte (including spaces, UTF-8 multi-byte octets and NUL) as uppercase `%XX`. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]
- ENC-7: `url_decode` decodes `%XX` escapes case-insensitively while leaving `+` literal per RFC 3986 and preserving raw bytes including UTF-8 and NUL. Empty input returns an empty string. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]
- ENC-8: `uuid_v4` reads 16 cryptographically random bytes from the OS CSPRNG, sets RFC 4122 version 4 and variant bits (`10xx`), and returns a 36-byte lowercase ASCII string `xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx`. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]
- ENC-9: `format_iso8601` formats Unix epoch milliseconds (including negative pre-1970 timestamps and leap years) as locale- and TZ-invariant UTC `YYYY-MM-DDTHH:MM:SS.sssZ` (24-byte ASCII), clamping timestamps outside `0000-01-01T00:00:00.000Z` through `9999-12-31T23:59:59.999Z` to those bounds. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]
- ENC-10: `parse_iso8601` parses strict `YYYY-MM-DDTHH:MM:SS[.f[f[f]]](Z|+HH:MM|-HH:MM)` with Gregorian leap-year validation, hour `00..23`, minute `00..59`, second `00..59`, optional 1–3 fractional millisecond digits, and offset range `00..23`/`00..59` into exact Unix epoch milliseconds. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]

## Errors

- ENC-E1: Base64 input with a length other than a multiple of four, a nonalphabet character including whitespace, incorrect padding or nonzero unused bits returns `IOError::Gremlin("Invalid Base64 input.")`. [src: ticket 173, RFC 4648 section 3, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-E2: Odd-length hexadecimal input or a non-hexadecimal character returns `IOError::Gremlin("Invalid hexadecimal input.")`. [src: ticket 173, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-E3: Truncated `%` escapes or non-hexadecimal escape digits in `url_decode` return `ok = false` with `"Invalid URL encoding."`. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]
- ENC-E4: Malformed syntax, impossible calendar dates (such as `2023-02-29` or `2026-13-01`), out-of-range times or offsets, wrong fractional digit count, lowercase `t`/`z`, or trailing bytes in `parse_iso8601` return `ok = false` with `"Invalid ISO-8601 timestamp."`. [src: ticket 184, runtime-re/tests/test_runtime.c] [no-case: native 0.6 runtime contract pending compiler wiring]

## Native bindings

The byte and string digest entry points are `pino_sha256_bytes` and `pino_sha256_str`. Both byte decoders use the same owned `PinoBytesResult` as file reads. `pino_url_encode`, `pino_url_decode`, `pino_uuid_v4`, `pino_format_iso8601`, and `pino_parse_iso8601` live in `runtime-re/pino_encoding.{h,c}`, returning `PinoString`, `PinoStrResult`, or `PinoIntResult`. On Windows, `pino_uuid_v4` dynamically loads and caches `SystemFunction036` from `advapi32.dll` (zero extra TCC `.def`/library imports); on POSIX it reads `/dev/urandom` and panics only if the OS CSPRNG fails.

See [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648.html), [RFC 3986](https://www.rfc-editor.org/rfc/rfc3986.html), [RFC 4122](https://www.rfc-editor.org/rfc/rfc4122.html), and [FIPS 180-4](https://nvlpubs.nist.gov/nistpubs/FIPS/NIST.FIPS.180-4.pdf).
