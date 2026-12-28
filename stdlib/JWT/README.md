# JWT

Sign and verify compact [JSON Web Tokens](https://www.rfc-editor.org/rfc/rfc7519.html) using HS256. This module has no dependencies beyond Pino's encoding, JSON and HMAC builtins.

```pino
from STD::JWT import Claims, VerifyOptions, sign_hs256, verify_hs256

fn main {
  val secret = env("JWT_SECRET") or { panic("Missing JWT_SECRET.") }
  if secret:byte_len < 32 { panic("Use a strong JWT secret of at least 32 bytes.") }
  val now = now_unix_ms() // 1000
  val claims = Claims {
    sub: "user-42",
    iss: "accounts",
    aud: "orders",
    iat: now,
    exp: now + 300,
    custom: map[string, string] { "role" -> "reader" }
  }
  val token = sign_hs256(claims, secret)
  val opts = VerifyOptions {
    secret: secret,
    expected_iss: "accounts",
    expected_aud: "orders",
    leeway_sec: 5
  }
  val verified = verify_hs256(token, opts) or { panic("Token rejected.") }
  println(verified:sub)
}
```

## Verification

Use an independently generated, high-entropy secret of at least 32 bytes for [HS256](https://www.rfc-editor.org/rfc/rfc7518.html#section-3.2). Enforce this at configuration time. An empty key produces an empty token when signing and `InvalidOptions` when verifying. Keep keys and tokens out of logs. The payload is readable by anyone holding the token.

- `verify_hs256` requires three nonempty segments, canonical unpadded Base64url, and an HS256 header. It rejects unsupported critical extensions and duplicate top-level keys. It compares the decoded signature with the HMAC of the original signing input via `constant_time_eq` before parsing the payload.
- `sub`, `iss`, `aud` and `jti` are strings. This API supports one audience. Custom claims are top-level strings. Registered names take precedence over entries in `custom`. Arrays, objects and other custom value types are rejected.
- `exp`, `nbf` and `iat` use integer Unix seconds. Signing omits zero time fields and empty registered strings. Verification checks expiration and not-before when present. An explicit `exp` of zero means the Unix epoch. If your policy requires expiration, reject verified claims with `exp == 0` as well.
- `now_unix_sec` defaults to zero, which reads the system clock. Pass a positive time for deterministic tests. Expiration is exclusive and not-before is inclusive. Nonnegative `leeway_sec` applies to both. Set nonempty expected issuer and audience values to require exact matches.
- `JWTError` distinguishes malformed input, disallowed algorithm, signature failure, invalid options, expiration, premature use, and issuer or audience mismatch.

Run `pino test stdlib/JWT/jwt_test.pino --strict --cc ftlc --unity --check-memory`.
