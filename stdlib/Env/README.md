# Env

Read process settings with optional dotenv defaults. Loading a file keeps the process environment unchanged.

```pino
from STD::Env import EnvMap, EnvError, load_dotenv

fn read_port(settings EnvMap) Result[int, EnvError] {
  return settings:require_port("PORT")
}

fn main {
  val settings = load_dotenv(".env") or { panic("Cannot read .env.") }
  val port = read_port(settings) or { panic(str(err)) }
  val debug = settings:get_bool("DEBUG", false) or { panic(str(err)) }
  println(port, debug)
}
```

Use `EnvMap {}` to read only OS settings, or `EnvMap { values: parse_dotenv(text), use_os: false }` for isolated configuration. With the default `use_os: true`, a process value takes precedence, including an empty string. `load_dotenv(path)` returns an `IOError` on read failure.

## File syntax

```dotenv
# Local development
export PORT=8080
DEBUG=off
LABEL='orders #1'
MESSAGE="line one\nline two"
```

Blank lines and full-line comments are ignored. An unquoted `#` after whitespace starts a comment. Both quote styles preserve interior spaces and support escaped quotes, backslashes, newline, carriage return and tab. Keys match `[A-Za-z_][A-Za-z0-9_]*`. The last valid assignment wins. The parser skips malformed lines and performs no shell expansion.

## Getters

| Call | Behavior |
| --- | --- |
| `get_string(key, fallback)` | Returns the string or the fallback directly. |
| `require_string(key)` | Requires a present key. An empty value counts as present. |
| `get_int(key, fallback)`, `require_int(key)` | Parse a signed integer. |
| `get_bool(key, fallback)` | Accepts true, 1, yes, on and false, 0, no, off, ignoring case. |
| `require_port(key)` | Requires an integer from 1 through 65535. |

Required and parsed getters return a result. Defaults apply only to missing keys. `EnvError::Missing(key)` and `EnvError::Invalid(key, detail)` never include the setting's value.

Run `pino test stdlib/Env/env_test.pino --strict --cc ftlc --unity --check-memory`.
