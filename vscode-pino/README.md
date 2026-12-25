# <img src="./logo.png" align="left" width="48" height="48" />&nbsp;Pino Language Support

VS Code extension providing Pino 0.5 syntax highlighting, language configuration, and built-in **Pino Language Server** (`pino lsp`) integration for **Pino Lang** (`.pino`) files.

[![Version](https://img.shields.io/badge/version-0.5.0-blue.svg)](#)
[![License](https://img.shields.io/badge/license-MIT-green.svg)](#)
[![VS Code](https://img.shields.io/badge/VS%20Code-%3E%3D%201.75.0-purple.svg)](#)

---

## Features

### IntelliSense (via built-in `pino lsp`)
* **Live Diagnostics**: Real-time parse and type-check errors as you type.
* **Hover Information**: Inferred types and symbol signatures on hover.
* **Go to Definition**: Jump directly to declarations of functions, types, fields, and variables.
* **Document Outline**: Symbol navigation for structs, enums, unions, interfaces, functions, and tests.
* **Completions**: Context-aware completions after `:`, `::`, and within local scopes.
* **Signature Help**: Parameter hints while calling functions and methods.
* **Inlay Hints**: Inline inferred type hints.

### Editing & Syntax (Pino 0.5)
* **Syntax Highlighting**: Keywords (`do`, `match`, `when`, `yield`, `assert`), modifiers (`pub`, `static`, `mut`), built-in types (`int`, `float`, `string`, `bool`, `byte`, `rune`, `regex`, `map`, `set`, `any`, `void`, `never`, `Pool`, `Handle`, `Option`, `Result`), operators (`and`, `or`, `not`, `is`, `//`, `->`, `..`, `..=`, `::`, `:`), decorators (`@attr`, `@@Testable`, `@@Generic`), char literals (`'a'`), raw strings (`r"..."`), regex strings (`re"..."`), and string interpolation (`$name`, `$(expr)`).
* **Smart Auto-Closing & Surrounding**: Automatic pairs for `{}`, `[]`, `()`, `""`, and `''`.
* **Indentation Rules**: Clean auto-indent and dedent for blocks, arrays, and parenthesized expressions.
* **Comment Toggling**: Single-line `#` comment toggling.

---

## Configuration

| Setting | Default | Description |
| :--- | :--- | :--- |
| `pino.lsp.enable` | `true` | Enable or disable the built-in Pino Language Server. |
| `pino.lsp.path` | `"pino"` | Path to the `pino` executable (defaults to `pino` on `PATH`). |
| `pino.lsp.args` | `["lsp"]` | Arguments passed to `pino` to start the language server. |

Use the Command Palette command **`Pino: Restart Language Server`** (`pino.restartServer`) after updating settings or rebuilding `pino`.

If the `pino` executable cannot be found, the extension displays a warning instructing you to install `pino` or configure `pino.lsp.path` instead of failing activation.

---

## Language Snippet Preview

```pino
module Entities

@@Testable
pub struct Player {
  name string
  hp int
  mut stamina int

  fn heal(amt int) -> int {
    val new_hp = hp + amt
    hp = if new_hp > 100 then 100 else new_hp
    return hp
  }
}
```

---

## Build & Install Locally

### 1. Build the Extension

```sh
cd vscode-pino
npm install
npm run compile
```

### 2. Install or Run

* **Local Extensions Directory**: Copy or symlink the `vscode-pino` folder to:
  * **Windows**: `%USERPROFILE%\.vscode\extensions\vscode-pino`
  * **macOS / Linux**: `~/.vscode/extensions/vscode-pino`
  Then reload VS Code.
* **Extension Development Host**: Open `vscode-pino` in VS Code and press **F5** to launch a new window with the extension active.
