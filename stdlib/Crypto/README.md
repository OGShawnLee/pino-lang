# STD::Crypto

Suppose a weather station sends a private note with a public station name. Both sides know the name. By including it as associated data, the receiver can check that the note belongs to that station.

<!-- check: ok -->
```pino
import STD::Crypto

fn main {
  val key = random_bytes(32):unwrap()
  val station = "north ridge":bytes()
  val note = "Snow at dawn":bytes()
  val packet = Crypto::seal_random(key, note, station):unwrap()
  val saved = Crypto::open_random(key, packet, station) or { println(Crypto::message(err)) return }
  println(bytes_to_string(saved):unwrap())
}
```

The program prints `Snow at dawn`. It creates a fresh key for this run. To read a saved packet later, keep the same 32-byte key secret and supply the same station name. The packet contains a 12-byte random nonce, the encrypted note and a 16-byte authentication tag. The station name travels separately.

## Choosing a nonce

Each encryption under a given key needs a unique nonce. Random nonces can collide. For a sender that needs guaranteed uniqueness, use `seal(key, nonce, plaintext, aad)` with a 12-byte counter that survives restarts. Senders sharing a key must coordinate their counters.

`seal` returns the ciphertext followed by the tag. Pass the nonce separately to `open(key, nonce, ciphertext_and_tag, aad)`. Both opening functions compare tags with `constant_time_eq` before decrypting. If the check fails, discard the packet. Use `[]byte` for associated data when there is none.

The lower-level `chacha20_xor` function provides no authentication. A key passed to `poly1305_mac` must be used for only one message.

## Deriving keys

Use `hkdf_sha256(salt, ikm, info, length)` to derive keys from a shared secret. Give each purpose a different `info` label. You can also call `hkdf_extract` once and pass its result to `hkdf_expand` with each label. Output lengths range from 1 to 8160 bytes.

For password-based keys, `pbkdf2_sha256(password, salt, iterations, length)` accepts 1 to 1000000 iterations and produces 1 to 1024 bytes. Generate a fresh random salt for each password and store it with the iteration count. Choose the count by timing derivation on your deployment hardware.

## Hashing and authenticating bytes

`sha512(data)` returns a 64-byte digest. Anyone can recompute a digest, so use `hmac_sha512(key, data)` when the receiver needs to verify a message using a shared secret. Compare the result with the received tag using `constant_time_eq`. The `sha512_hex` and `hmac_sha512_hex` variants return hexadecimal strings.
