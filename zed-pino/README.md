# Pino for Zed

Zed editor extension providing Tree-sitter syntax highlighting, bracket matching, indentation, outline symbols, and integration with the built-in `pino lsp` language server.

## Contents

- `extension.toml` — Zed extension manifest (`pino-lsp` + local `pino` grammar)
- `src/lib.rs` — Rust WASM hook launching `pino lsp`
- `languages/pino/` — Zed language config and Tree-sitter queries (`highlights.scm`, `brackets.scm`, `indents.scm`, `outline.scm`)
- `grammars/tree-sitter-pino/` — Local Tree-sitter grammar and corpus tests for Pino 0.5

## Installing as a Dev Extension

1. Open Zed.
2. Open the Extensions view (`Ctrl+Shift+X` / `Cmd+Shift+X` or Command Palette → `zed: extensions`).
3. Click **Install Dev Extension**.
4. Select this `zed-pino/` directory.
5. Open any `.pino` file to activate syntax highlighting and `pino-lsp`.

## Configuring `pino` LSP

By default, the extension searches `PATH` for `pino` and runs `pino lsp`.

To point Zed at a specific local build (for example, a NativeAOT `pino.exe`), add the following to your Zed `settings.json`:

```json
{
  "lsp": {
    "pino-lsp": {
      "binary": {
        "path": "C:\\path\\to\\pino.exe",
        "arguments": ["lsp"]
      }
    }
  }
}
```

## Updating the Grammar Commit

`extension.toml` currently points `[grammars.pino]` at the local monorepo checkout:

```toml
[grammars.pino]
repository = "file:///C:/dev/Systems%20Programming/Pino"
path = "zed-pino/grammars/tree-sitter-pino"
commit = "75ded2eb81db9d18d1eca0f21f0e84bc4f35e60e"
```

After merging grammar changes onto `main`:

1. Get the new commit SHA with `git rev-parse HEAD`.
2. Update `commit` in `zed-pino/extension.toml`.
3. Rebuild/reload the dev extension in Zed.

When publishing `tree-sitter-pino` as a standalone repository later, replace `repository` with its GitHub URL, remove `path` (if the grammar is at the repo root), and pin `commit` to the release commit.

## Development

### Tree-sitter grammar

```powershell
cd zed-pino\grammars\tree-sitter-pino
npx --yes tree-sitter-cli generate
npx --yes tree-sitter-cli test
```

### Rust WASM extension

```powershell
rustup target add wasm32-wasip2
cd zed-pino
cargo build --release --target wasm32-wasip2
```
