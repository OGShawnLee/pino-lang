# Base64, hexadecimal and SHA-256

These signatures describe the 0.6 native runtime contract for compiler integration.

## Signatures

```pino
base64_encode(data []byte) string
base64_decode(text string) Result[[]byte, IOError]
hex_encode(data []byte) string
hex_decode(text string) Result[[]byte, IOError]
sha256(data []byte) string
sha256_str(text string) string
```

## Rules

- ENC-1: `base64_encode` uses the standard Base64 alphabet with `+` and `/`, required trailing `=` padding and no line breaks. [src: ticket 173, RFC 4648 sections 3 and 4, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-2: `base64_decode` accepts canonical standard Base64 and returns the original bytes. [src: ticket 173, RFC 4648 sections 3 and 4, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-3: `hex_encode` emits two lowercase hexadecimal digits per byte, and `hex_decode` accepts either case. [src: ticket 173, RFC 4648 section 8, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-4: Both encoders and both decoders accept empty input and return empty output. [src: ticket 173, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-5: `sha256` hashes the supplied bytes and `sha256_str` hashes the exact string bytes including any NUL, each returning 64 lowercase hexadecimal digits. [src: ticket 173, FIPS 180-4 section 6.2, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]

## Errors

- ENC-E1: Base64 input with a length other than a multiple of four, a nonalphabet character including whitespace, incorrect padding or nonzero unused bits returns `IOError::Gremlin("Invalid Base64 input.")`. [src: ticket 173, RFC 4648 section 3, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- ENC-E2: Odd-length hexadecimal input or a non-hexadecimal character returns `IOError::Gremlin("Invalid hexadecimal input.")`. [src: ticket 173, runtime-re/tests/test_runtime.c test_encoding] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]

## Native bindings

The byte and string digest entry points are `pino_sha256_bytes` and `pino_sha256_str`. Both decoders use the same owned `PinoBytesResult` as file reads.

See [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648.html) and [FIPS 180-4](https://nvlpubs.nist.gov/nistpubs/FIPS/NIST.FIPS.180-4.pdf).
