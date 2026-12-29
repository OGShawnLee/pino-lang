# S3

Sign S3 requests and presigned URLs with AWS Signature Version 4. The client uses Pino's built-in HTTP transport.

```pino
from STD::S3 import S3Config, new

fn main {
  val cfg = S3Config {
    endpoint: "http://127.0.0.1:9000",
    access_key: env("AWS_ACCESS_KEY_ID"):unwrap(),
    secret_key: env("AWS_SECRET_ACCESS_KEY"):unwrap(),
    bucket: "files"
  }
  val client = new(cfg)
  val response = client:put_object("", "hello.txt", "Hello", "text/plain"):unwrap()
  if response:status == 200 { println(client:presign_get("", "hello.txt", 60)) }
}
```

Use a trusted endpoint including the scheme, an ASCII host and optional port and path prefix. Bucket names must be DNS-safe lowercase ASCII labels (`a-z`, `0-9`, `-`, `.`, length 3-63, no leading/trailing dot or hyphen, no `..`, `.-` or `-.`). Pass raw object keys; empty keys, leading `/`, backslashes, control characters (`< 0x20`, `0x7f`) and `.`/`..` path segments are rejected. Slashes are preserved and other reserved bytes are percent encoded. An empty bucket argument selects the configured bucket. Defaults are path-style addressing and region `us-east-1`. Set `path_style: false` for bucket-prefixed hosts, `region: "auto"` for R2, and `session_token` for temporary credentials.

`put_object`, `get_object`, `head_object` and `delete_object` return `Result[HTTPResponse, IOError]`. Check `status` for service errors including 404. The current transport supports plain HTTP and UTF-8 bodies up to 1 MiB. Use it only on a trusted local connection. HTTPS URLs can be presigned offline for use by a TLS-capable client. Treat presigned URLs as credentials.

Client methods `presign_get` and `presign_put` use the current time. The module functions accept `(cfg, bucket, key, expires_sec, now_ms)` for deterministic signing. Expiration must be 1 through 604800 seconds. An invalid expiration or missing bucket or key returns an empty string.

The tests use AWS's [signed GET example](https://docs.aws.amazon.com/AmazonS3/latest/developerguide/sig-v4-header-based-auth.html) and [presigned URL example](https://docs.aws.amazon.com/AmazonS3/latest/developerguide/sigv4-query-string-auth.html). The loopback test runs the same test executable twice using PowerShell on Windows or sh on Unix so the client and server each have a main thread. It needs no credentials or external service.
