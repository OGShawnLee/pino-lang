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

## Microsoft.Web.WebView2

The Windows desktop kit uses the unmodified header and x64 loader from
[Microsoft.Web.WebView2 1.0.4443.33](https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4443.33/microsoft.web.webview2.1.0.4443.33.nupkg).
The [SDK manifest](tools/webview/manifest.json) pins the package and file hashes.
The Evergreen WebView2 Runtime is installed separately.

When distributing WebView2Loader.dll, include the SDK's LICENSE.txt in the
accompanying materials. Its BSD-3-Clause terms are reproduced below.

Copyright (C) Microsoft Corporation. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

   * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
   * Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following disclaimer
in the documentation and/or other materials provided with the
distribution.
   * The name of Microsoft Corporation, or the names of its contributors
may not be used to endorse or promote products derived from this
software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
