# Pino site

The website for the Pino programming language, built with [Astro](https://astro.build).

## Commands

Run these from `pino-site-next/`:

| Command | What it does |
| :--- | :--- |
| `bun install` | Install the dependencies. |
| `bun dev` | Start the local server at `localhost:4321`. |
| `bun run build` | Build the site into `dist/`. |
| `bun run check:pino` | Check the site examples, the five guide chapters and the repository README with Pino 0.5.0. |

By default the checker builds `../pino-csharp-re/Pino.Cli` with the .NET 11 SDK. To use an installed Pino 0.5.0 instead, set `PINO_BIN` to the executable path. In PowerShell, run `$env:PINO_BIN = (Get-Command pino).Source` before `bun run check:pino`.

## Content

- Pino snippets live in `src/snippets/`. A `name.pino` file must pass the checker; a `name.out.txt` next to it holds its exact output. A `name.fail.pino` file must fail, with the exact message in `name.fail.txt`. `bun run check:pino --update` rewrites those files from the compiler.
- The language guide is rendered from `../docs/guide/` at build time; the site never keeps a copy.
- The benchmark tables and chart read the pinned Windows x64 sweep in `src/lib/benchmarks.ts`. Update the file selection and review the accompanying release copy together. The home examples and the guide both use the VS Code grammar from `../vscode-pino/syntaxes/`.
- Markdown examples are type-checked without running them. The checker reads the guide’s `<!-- check: ... -->` annotations, groups related files into temporary projects and verifies expected error codes against `pino check --json`.

## Fonts

- Satoshi (text) loads from [Fontshare](https://www.fontshare.com/fonts/satoshi). Its license forbids redistributing the font files, so they are never committed (`public/fonts/Satoshi-*.woff2` is ignored).
- Nordwand Mono (code) and Cormorant Garamond italic (one line per section) are self-hosted from `public/fonts/` under the SIL Open Font License.
