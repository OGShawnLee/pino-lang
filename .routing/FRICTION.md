# FRICTION

Rolling log of workflow, tooling, test, and doc friction (`## Friction (max 2)`) plus compiler/runtime performance opportunities (`## Perf Opportunities (max 4)`) reported by workers in ticket `changelog.md` files.

**Rule:** Workers report at most 2 workflow complaints and up to 4 concrete perf opportunities per ticket (what happened / exact file & redundant work, repro/probe, cost or estimated gain) and do **not** fix out-of-scope items inside their ticket. The router logs real/high-leverage items here and batches them into dedicated cleanup or optimization tickets.

## Perf Opportunities (Open)

- *(Active perf wave `145`–`148` targeting `sort` loop/div/vec-hoist, `lexer` switch/string-match + inline SSO substring, and `regex` inner-literal `memchr` prefilter + `re:count(text)`. Workers will append newly spotted opportunities here.)*

## Open

- **Ticket `113`:** `spec/rules.json` had no `borrow` keyword matches (minor test-spec wording mismatch; tests use `vector` instead).
- **Ticket `117`:** New `.cs` files created on Windows default to CRLF, tripping `dotnet format whitespace` until converted to LF (consider adding `end_of_line = lf` reminder in worker setup or `.gitattributes`).
- **Ticket `119`:** `SpecLintTests.EveryDecisionHasAValidStatus` requires lowercase `Status: accepted` (tickets should always spell it lowercase).
- **Ticket `122`:** `benchmarks/data/` is gitignored and absent in fresh worktrees, so standalone runs of `benchmarks/{lexer,word-count,regex}/main.pino` need `benchmarks/data/` generated (`benchmarks/run.py`) or copied from the main checkout first.
- **Ticket `132`:** `tools/verify.ps1 -Format -ChangedOnly` calls `git status --porcelain` without `-uall`, omitting new `.cs` files inside untracked subdirectories until staged.
- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes diagnostics to `stderr` (inconsistent stream convention across CLI subcommands).
- **Ticket `137`:** `tools\verify.ps1 -Quick -Filter "SpecLintTests"` cold-built the full .NET solution (~1m 22s) in a fresh worktree for a 1s docs-only lint check.

## Resolved (recent)

- `.gitignore:31:*.out` hid new `conformance/**/*.out` files from `git status` → added `!conformance/**/*.out` in `127` (`34e96be`).
- Workers running redundant full `dotnet format pino-csharp-re/Pino.sln --verify-no-changes` (~1–2.5 min per ticket on top of `-Format -ChangedOnly` + router's full format) → removed from worker `spec.md` checklists (`122`/`123`/`129`/`130`/`132`); router runs the single full format check.
- `benchmarks/run.py` forced NativeAOT rebuild on every run (`~80–98 s`) → added `--no-rebuild` in `121` (`75ded2e`).
- `PINO_CONFORMANCE_STATUS=1` unbatched conformance status generation (`2m 16s`) → batched across 8 parallel shards via `BatchedCRunner` (`16 s` test duration, 8.5× faster) in `121` (`75ded2e`).
- `setup-worktree.ps1` `gcc --version | Select-Object -First 1` early-pipe-close exit `-1` → fixed in `110` (`f04293b`).
- `verify.ps1` `DOTNET_gcServer=0` slowing `dotnet build` (`51 s → 28 s`) → fixed in `110` (`f04293b`).
- `spec/rules.json` raw-byte CRLF mismatch on Windows `core.autocrlf=true` → fixed in `112` (`1ae4416`).
