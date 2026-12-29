# GZIP

Compress bytes in pure Pino. Choose gzip for a gzip file, zlib for a zlib stream, or raw DEFLATE when the surrounding protocol supplies its own framing.

```pino
from STD::GZIP import gzip_compress_string, gzip_decompress_string, zlib_compress, zlib_decompress_limited, deflate, inflate

fn main {
  val text = "Hello, Pino!"
  val member = gzip_compress_string(text)
  assert gzip_decompress_string(member):unwrap() == text

  val data = text:bytes()
  val stream = zlib_compress(data)
  assert zlib_decompress_limited(stream, 1024):unwrap() == data
  assert inflate(deflate(data)):unwrap() == data
}
```

## Byte APIs

| Format | Encode | Decode | Decode with an output limit |
| --- | --- | --- | --- |
| Raw DEFLATE (RFC 1951) | `deflate` | `inflate` | `inflate_limited` |
| GZIP (RFC 1952) | `gzip_compress` | `gzip_decompress` | `gzip_decompress_limited` |
| Zlib (RFC 1950) | `zlib_compress` | `zlib_decompress` | `zlib_decompress_limited` |

Encoders take `[]byte` and return `[]byte`. The encoder uses bounded LZ77 searches in a 32 KiB window and fixed Huffman codes. It falls back to stored blocks when those are smaller or equal. Use `deflate_stored(data)` to force stored blocks.

Decoders take `[]byte` and return `Result[[]byte, string]`. They accept stored, fixed and dynamic blocks. The default output limit is 16 MiB. Limited variants take a second argument, `max_bytes int`, which replaces that limit. Zero permits only empty output. Handle failures on untrusted input before using the result.

Supply one complete stream or one gzip member. Trailing bytes and concatenated members are rejected. GZIP skips optional extra fields, names, comments and header CRCs, then checks the data CRC and uncompressed size. Zlib checks the advertised window and Adler-32 and rejects preset dictionaries.

`gzip_compress_string` encodes a string as UTF-8. `gzip_decompress_string` returns `Result[string, string]` and rejects invalid UTF-8.

## Checksums

`crc32(data)` and `adler32(data)` return unsigned 32-bit values represented as Pino integers. To process chunks, start with 0 for `crc32_update(crc, chunk)` or 1 for `adler32_update(sum, chunk)` and pass each result into the next call.
