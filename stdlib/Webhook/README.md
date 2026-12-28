# Webhook

Sign and verify the exact request body before parsing it. Timestamps and tolerance are in Unix seconds and seconds respectively.

```pino
from STD::Webhook import WebhookVerifier, sign_timestamped, sign_github, sign_slack

fn main {
  val key = env("WEBHOOK_SECRET"):unwrap()
  val verifier = WebhookVerifier { secret: key, tolerance_sec: 300 }
  val body = "hello"
  val now = now_unix_ms() // 1000
  val header = sign_timestamped(key, body, now)
  assert verifier:verify_timestamped(body, header, now)
  assert verifier:verify_github(body, sign_github(key, body))
  assert verifier:verify_slack(body, sign_slack(key, body, now), now, now)
}
```

| Format | Header | HMAC-SHA256 input |
| --- | --- | --- |
| Timestamped | `t=<seconds>,v1=<hex>` | `<seconds>.<body>` |
| GitHub | `X-Hub-Signature-256: sha256=<hex>` | Raw body |
| Slack | `X-Slack-Signature: v0=<hex>` | `v0:<seconds>:<body>` |

Pass the header value without the header name. For Slack, pass the request timestamp separately, then the receiver's current time. Timestamped verification requires one canonical decimal timestamp and accepts multiple lowercase hexadecimal v1 signatures for rotation. It checks each candidate with `constant_time_eq`. Verification rejects empty secrets.

The default tolerance is 300 seconds in either direction, inclusive. A zero tolerance requires the same second. A time window allows repeated deliveries inside that window. GitHub's signature carries no timestamp. Store delivery IDs separately when duplicate processing matters.
