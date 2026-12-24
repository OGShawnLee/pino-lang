# FRICTION

Rolling log of workflow, tooling, test, and doc friction reported by workers (`## Friction (max 2)` in ticket `changelog.md` files).

**Rule:** Workers report at most 2 complaints per ticket (what happened, exact repro, time/effort cost) and do **not** fix out-of-scope friction inside their ticket. The router logs real/recurring items here and batches them into small cleanup tickets every few runs.

## Open

- **Ticket `113`:** `spec/rules.json` had no `borrow` keyword matches (minor test-spec wording mismatch; tests use `vector` instead).
- **Ticket `117`:** New `.cs` files created on Windows default to CRLF, tripping `dotnet format whitespace` until converted to LF (consider adding `end_of_line = lf` reminder in worker setup or `.gitattributes`).

## Resolved (recent)

- `setup-worktree.ps1` `gcc --version | Select-Object -First 1` early-pipe-close exit `-1` → fixed in `110` (`f04293b`).
- `verify.ps1` `DOTNET_gcServer=0` slowing `dotnet build` (`51 s → 28 s`) → fixed in `110` (`f04293b`).
- `spec/rules.json` raw-byte CRLF mismatch on Windows `core.autocrlf=true` → fixed in `112` (`1ae4416`).
