# Third-Party Notices

This release of Pino Lang includes the following third-party software.

## Tiny C Compiler (TinyCC / TCC)

- **Version:** 0.9.27
- **License:** GNU Lesser General Public License, version 2.1 (LGPL-2.1)
- **Bundled on:** Windows (`x64`) under `tooling/tcc/`
- **Modifications:** Unmodified. The Windows build is the official `tcc-0.9.27-win64-bin.zip` distribution.
- **Official source code:**
  - Windows binary archive: <https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27-win64-bin.zip>
  - Project homepage: <https://bellard.org/tcc/>
  - Repository: <https://repo.or.cz/tinycc.git>
- **License text:** The full LGPL-2.1 license text (`COPYING`) is included in the official TinyCC source distribution and at <https://www.gnu.org/licenses/old-licenses/lgpl-2.1.txt>.

TinyCC is invoked as a separate command-line tool (`tooling/tcc/tcc.exe`) on Windows when compiling Pino programs with `--c` or `pino build`.

## SQLite

SQLite-enabled kits use the [official SQLite 3.55.0 amalgamation](https://sqlite.org/2026/sqlite-amalgamation-3550000.zip).
The authors have [dedicated SQLite to the public domain](https://sqlite.org/copyright.html).
The kit builds the unmodified engine as a static library and, on Windows, a private DLL.
The [source manifest](tools/sqlite/manifest.json) records the archive digest, source ID and build options.

## FTLC

FTLC is an optional external compiler for local development. The SQLite kit does not redistribute FTLC.
