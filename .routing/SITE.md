# SITE

The tracker for the [site router](../.claude/skills/site-router/SKILL.md) covers `pino-site-next/` and the root README. Keep one short entry per finished ticket.

## v0.6.0 bilingual refresh · 2026-12-30

- **Role split (owner, 2026-12-30):** Gemini Neon (High) acts as Site Router authoring all human-written copy (`pino-prose`, zero em-dashes), verified Pino snippets, and route plans; GPT-6.3 Astra (`high`) implements Astro UI, CSS, animations, and layout checks strictly from router specs.
- **S13 + S13b · Foundation, extensible i18n, and Landing Page (`/` and `/es/`):**
  - Fixed `PineTexture.astro` abrupt right-edge cutoff by moving it full-width inside `.hero` with dual soft fade masks.
  - Added extensible i18n architecture (`src/i18n/locales.ts`, ready for `en`, `es`, `fr`, `ru`, `zh`, `ja`, shipping `en` and `es` now) with `EN / ES` header switching.
  - Replaced tabbed `Examples.astro` with 5 open scrollable editorial bands (`delivery.pino`, `timer.pino`, `playlist.pino`, `lambdas.pino`, `rest_api.pino`), added the Go/V + self-hosted compiler compactness/speed story, bespoke botanical SVG icons (`PillarIcon.astro`), and a data-driven benchmark preview chart (`BenchPreview.astro`).
- **S14 + S14b · Bilingual Learn Guide and 35-Module Standard Library (`/learn/`, `/stdlib/` in EN and ES):**
  - Wired `src/content.config.ts`, `src/lib/guide.ts`, and `src/lib/remark-guide-links.mjs` to render all 10 EN and 10 ES chapters from `docs/guide/` directly at build time, grouped into their two parts with 1-to-1 `EN / ES` switching, matching horizontal card padding (`1.6rem`), and compact top + prominent bottom chapter navigation (`GuideNav.astro`).
  - Created `/stdlib/` and `/es/stdlib/` (`src/data/stdlib.ts`, `StdlibPage.astro`) cataloging all 35 `STD::` modules in 6 categories with accent-normalized live search, category pills, progressive no-JS fallback, and direct GitHub links.
- **S15 · Bilingual Install, Performance, and Games (`/install/`, `/performance/`, `/play/` in EN and ES):**
  - Rewrote `/install/` around single-command portability, fixed the broken link to `first-program`, and removed internal repo references (`.routing/PROGRESS.md`).
  - Rewrote `/performance/` around modest laptops and greener computing, added `DataScienceBench.astro` (verified Pino stdlib vs Python 3.14), localized all charts/tables, and tucked hardware/commits/raw files into a collapsible methodology block.
  - Rewrote `/play/` cleanly for human players, removing `--headless` and `--seed`.
- **S16 · Bilingual Status, About, and README Sync (`/status/`, `/about/` in EN and ES + `README.md`):**
  - Rewrote `/status/` around honest v0.6.0 capabilities and plain-language memory explanations, and `/about/` with the anonymous poetic origin story, the three meanings of the name Pino (terminal friendliness, pine trees and earth, and Pino from *Ergo Proxy*), Go/V + self-host craft, and localized `ErrorBlock.astro`.
  - Synced root `README.md` (`pino-prose`, zero em-dashes, 3 verified snippets).
- **S17 · Expressive Inner-Page Redesign, Bespoke SVG Art, Motion, and Fresh 2026-12-30 Benchmarks:**
  - Switched `src/lib/benchmarks.ts` and all charts/tables to `benchmarks/results/2026-12-30-windows-x64.json` (unreleased v0.6.0 self-hosted compiler, 9 languages incl. `pino-ftlc`, `8/10` wins and `1.77x` geomean vs Rust) and added `RestBench.astro` (Pino `STD::REST` + `@@JSON` vs Go 1.27.1: `57,541` GET RPS, `8x` less RAM, `11.5x` smaller binary) alongside `DataScienceBench.astro` and updated `README.md`.
  - Replaced uniform stacked `<Section>` rows across `/install/`, `/performance/`, `/play/`, `/status/`, and `/about/` (EN and ES) with page-specific expressive layouts, interactive OS/mode switchers, animated terminal & memory flow (`MemoryDiagram.astro`), illustrated game covers (`GameCover.astro`), editorial pull-quote + *Ergo Proxy* / pine / terminal emblems (`NameEmblem.astro`), and reduced-motion-safe animations (Clipen MCP was unavailable in Codex, so Astra XHigh hand-crafted multi-layered inline SVGs).
  - Full site verified at 36/36 bilingual pages (0 warnings, 36/36 CSS linked, 140/140 `check:pino` passing, 0 em-dashes across all 16 non-guide HTML pages and `README.md`, fresh 2026-12-30 tokens confirmed, 0 stale 2026-12-25 claims).
- **S17b + S18 · Final Polish (Play dev SSR fix, 15-combo interactive benchmarks, Day/Night inner-hero engravings, and Fullscreen Mobile Menu):**
  - Fixed `/play/` and `/es/play/` SSR module loading (`16/16` live dev routes returning `200 OK`), removed the out-of-place `ErrorBlock` from `/about/`, upgraded `TimeRatios.astro` with sleek single-line controls and all 15 `(Pino high/medium/FTLC) x (Rust/Go/Bun/C#/Python)` interactive comparisons, and replaced legacy `pine_branches_texture.jpg` with fresh Day/Night ImageGen engravings (`inner-pines-day.webp`, `inner-pines-night.webp`).
  - Upgraded mobile navigation (`<= 63rem`) in `Header.astro` to a native fullscreen `<dialog>` drawer with bespoke dual-tone `MenuIcon.astro` SVGs, localized subtitles, staggered motion, ambient day/night pines, and a synced utility dock while leaving desktop pixel-identical.
  - Enabled Astro `<ClientRouter />` (`astro:transitions`) in `BaseLayout.astro` with `astro:before-swap` theme persistence and `onPage` `AbortController` lifecycle cleanup across every interactive script (CLS `0` mobile / `< 0.0003` desktop across 192 navigations), and updated Go's bar in `BenchPreview.astro` to crisp Go cyan-blue (`light-dark(#15809d, #6ec7df)`).
- **S19 · Sticky Header & Install/Performance Polish:**
  - Made `Header.astro` sticky with smooth hide-on-scroll-down / reveal-on-scroll-up via `onPage` (`AbortController`), keyboard-focus protection, drawer support, and `scroll-padding-top` in `global.css`.
  - Fixed `/install/` step badges to exact circles (`width === height`), replaced the detached optimization gradient bar in `Modes.astro` with per-level badges and 3-pip meters, and removed `<Modes />` from `/performance/` Methodology while rewriting it in plain EN/ES prose with a link to `/install/#modes`.

## v0.5.0 · 2026-12-26

- **S12 · One release pass for #12 and #14.** GPT-6.3 Astra (XHigh) directed the design, implemented the Astro site and verified the integrated result. Two native Astra (XHigh) workers covered the README and the snippet checker. No Gemini model was used. The owner authorized the redesign and limited writes to the site, README and these two routing files, so this entry replaces a separate ticket folder.
  - Retain the tagline and editorial pines. Pair new day/night valley engravings (ImageGen, WebP) with the existing watercolor branches. Serif headlines, Cormorant italic, Satoshi via Fontshare, Nordwand Mono for code. Theme follows the OS until explicitly changed. The home examples come from checked fixtures. `/play/` now covers terminal games. A browser playground remains deferred.
  - Pin the December 25 Windows sweep, include medium, distinguish work from process time, and show measured memory, sizes and balanced allocations. Share the native build instructions across pages. Separate released capabilities, experiments and 0.6 plans. Keep the concise project history in About and README.
  - Verified `bun run build` (12 pages, 0 warnings, 5 ordered guide routes), `bun run check:pino` (119/119 with NativeAOT v0.5.0 via `PINO_BIN`), 343 benchmark cells, 290 internal references, interactive controls and 48 screenshots (1280/390, light/dark). The site reads the guide and VS Code grammar directly. The build preserves logical paths through a Windows junction so Astro links its CSS.

The November decisions below document the 0.4 release. S12 supersedes conflicting design, staffing and launch notes.

## Goals (owner, 2026-11-23)

- Bring the site in line with the rewritten `README.md`: the pitch (a language for people and AI), the memory model (values, reference counting, no garbage collector), what Pino is good for, strengths and weaknesses, status and roadmap, the story (option B), and how Pino is made (AI usage).
- Remove the "AI-slop" feel left by earlier versions made with Gemini Flash / Argon.
- Serve the language guide from `docs/guide/` (rendered at build time, never copied).
- For the 0.4 release: download and install instructions for the new `pino`, an "upgrading from 0.3" page, and the browser playground on the new compiler (`Pino.Wasm`, from compiler ticket 070).

## Owner answers (2026-11-23)

- **Uncommitted site changes:** the owner's uncommitted edit to `src/components/CoreTruths.astro` will be rewritten anyway, so it doesn't block. Don't build on it or try to preserve it. Ask the owner before discarding it from the working copy.
- **Design freedom:** probably **a whole redesign**. Propose one in the audit, with the current look as the comparison, and confirm the direction with the owner before ticketing it.
- **Workers:** **Claude Opus 5.5 for UI, design and copy** (the owner finds Opus best for UI). **Gemini 4 Neon Low for side tasks**: small mechanical fixes, config, link checks, asset moves.
- **`README.md` belongs to the site router.** It's the project's public face, so keep it consistent with the site. Language facts in it must still match `spec/` and pass `pino-re check`.

## First session (for the site router)

1. Read CONTEXT.md, this file, HANDOFF.md and README.md.
2. Read `pino-site-next/`: the structure, the pages, the components, the build, the existing playground wiring and the content sources.
3. Write an **audit** in `.tickets/S01-site-audit/audit.md`:
   - every page, with what it says
   - where it disagrees with the README
   - every "AI-slop" pattern, quoted
   - performance and accessibility problems
   - how the playground works today (it uses the legacy `WASMBridge.cs`)
   - what's needed to render `docs/guide/`
4. Propose an ordered plan of S-tickets to the owner. Don't dispatch before the owner approves.

## Decisions (owner, 2026-11-24)

- **Direction: editorial minimal with pines.** The approved mockup is `.tickets/S01-site-audit/mockup-editorial-pines.html` (the reference for every visual ticket):
  - light background by default, dark when the visitor's system asks for it
  - faint watercolor pine branches; a few slow falling pine needles on the first screen only (paused off screen, still under reduced motion)
  - no emoji; a plain wordmark until there's a logo
- **Fonts:**
  - Satoshi (300, 400, 500, italic 400) for text, **loaded from Fontshare** (owner, 2026-11-24; its license forbids committing the files)
  - Nordwand Mono (400, 500) for code, self-hosted (OFL)
  - Cormorant Garamond italic 500, only for the one green italic line per section, self-hosted (OFL)
- **Hosting: Vercel** (owner: the project already exists there). The build reads `../docs/guide`, `../benchmarks/results` and `../vscode-pino`, so the Vercel project must include files outside its root directory. `pnpm check:pino` needs .NET and runs locally or in CI, not on Vercel.
- **Light and dark** follow the visitor's system setting (no toggle yet).
- **Styling: plain CSS for now** (design variables in `global.css`, scoped styles in components). **UnoCSS is a pending task** (owner, 2026-11-24): bring it back with the same tokens, Satoshi through its web-fonts preset, and convert the components, in a later ticket after the release work.
- **Package manager: Bun** (owner, 2026-11-24; switched in `457b549`). Every ticket uses `bun`.
- **Poetic lines come from the README or are approved by the owner.** Workers may suggest new ones in their change log, never publish them. Approved so far: "Growing slowly, as a pine tree does."
- **Taste stays in one place.** The site router builds the foundation and home page itself (S03), as an owner-approved exception to "the router doesn't build". Later tickets compose pages from S03's components and colors only; no new colors, fonts, shadows or effects unless the ticket names them.
- **Workers (owner, 2026-11-24; Opus quota is short):** Opus is only for the router and S03. Gemini 4 Neon (Medium/High) does pages and engineering, Gemini 4 Hydrogen (Medium) does mechanical work. Every result is checked against the mockup with screenshots at 1280 px and 390 px, light and dark.
- **The footer** keeps "Edgar Vázquez García (OGShawnLee) · Universidad Veracruzana" (owner). The story itself stays the README's version; no other personal details.
- **Code coloring** reads `vscode-pino/syntaxes/pino.tmLanguage.json` at build time (one grammar for the editor and the site).
- **Logo:** Neon High proposes 3–4 directions (S10); the owner chooses.
- **Release:** the site update ships together with Pino 0.4.

## Tickets

| # | Ticket | Worker | Needs |
| :--- | :--- | :--- | :--- |
| S02 | Cleanup: drop Svelte, bits-ui and UnoCSS, the old components and the starter README; move art to `src/assets/`; the `check:pino` script | Hydrogen Medium | — |
| S03 | Foundation and home page | site router (Opus) | S02 |
| S04 | README refresh for 0.4 | Neon Medium | — |
| S05 | Status, Performance, About and Install pages (mirror the README) | Neon Medium | S03, S04 |
| S06 | Learn: render `docs/guide/` | Neon Medium | S03 |
| S07 | Playground on `Pino.Wasm` *(deferred post-launch, owner 2026-11-29)* | Neon High | S03 |
| S08 | *(folded into S05)* | — | — |
| S09 | Launch: restore `public/fonts/`, accessibility, links, performance, deploy | Neon Low | S11 |
| S10 | Logo proposals *(deferred post-launch, owner 2026-11-29)* | Neon High | — |
| S11 | 0.4.0 performance, memory-model, roadmap & README refresh | Neon Low | S05, `2026-11-27` benchmarks |

- **S02 cleanup** (`217725d`, Hydrogen Medium, fresh thread; clean first pass): removed Svelte, bits-ui, UnoCSS, the seven old components and five unused images; art moved to `src/assets/images/`; Nordwand Mono committed, Satoshi gitignored; `pnpm check:pino` checks `src/snippets/` (`.out.txt` exact output, `.fail.txt` exact error) and ```` ```pino ```` blocks in `src/**/*.md(x)`, never using a `pino` on PATH.
  - Router verification: `pnpm build` 1 page, 0 warnings; `check:pino` 2/2; scope only `pino-site-next/`. The owner's `CoreTruths.astro` edit was discarded (approved).

- **S03 foundation and home page** (`fde87ac`, site router; approved by the owner 2026-11-24): tokens, fonts, Header/Footer, the reusable components (Hero, Section, CodeBlock, ErrorBlock, BenchTable, StatusLists, Commands, PineTexture, PineNeedles, Placeholder), Shiki with the `vscode-pino` grammar, benchmark tables read from `benchmarks/results/` at build time, and the home page. Placeholders for the other six routes.
  - Verified: 7 pages, 0 warnings; `check:pino` 4/4; rendered at 1280 and 390 px, light and dark. First load about 260–300 KB (fonts about 175 KB). Added `sharp` (image optimization) and `shiki`; `compressHTML: false`. Satoshi moved to Fontshare before merging; the build works without the local files.

- **S04 README for 0.4** (`a6edc4a`, Neon Medium, fresh thread; **ended its turn early once, finished after one nudge**): install and upgrading from 0.3, per-OS requirements (TinyCC on Windows only), commands from `pino --help`, a `### Tests` tour entry with the real failing-assert output, status and roadmap for 0.4, games in `games/`, PinoQuest removed, and a Performance section with the headline table and the claims worded as 088/090 allows.
  - Router verification: all 15 ```` ```pino ```` blocks pass the new checker; numbers match the results file; story, *Why "Pino"* and *How Pino is made* untouched. Hello world is now about 124 KB on Windows (was 25 KB on the old TCC + Boehm build).
- **S05 Status, Performance, About and Install** (`0072cae`, Neon Medium, fresh thread; clean first pass): four pages composed from S03's components with the README's words; a new `FactTable`; the full 11-benchmark table on `/performance/`; the story word for word on `/about/`.
  - Router verification: build 7 pages, 0 warnings; screenshots at 1280 (Status, Performance, light) and 390 (About, Install, dark) match the home page's look. Router fix folded in: `FactTable` stacks rows on phones.
- **S06 Learn** (`d389394`, Neon Medium, fresh thread; clean first pass): `/learn/` and one page per `docs/guide/*.md`, rendered at build time through a content collection; links rewritten by an mdast plugin (Astro 7 renders Markdown with Sätteri, not remark); contents list (sticky on wide screens, folded on phones); previous/next links; `Prose` and `GuideNav` components.
  - Router verification: 10 pages, 0 warnings; `/learn/` and `/learn/surprises/` checked at 1280 light and 390 dark. Router fix folded in: guide pages drop the hero lead (it repeated the first paragraph).
- **Bun** (`457b549`, router): `bun.lock` replaces `pnpm-lock.yaml`; `@astrojs/markdown-satteri` is a direct dependency. `bun run build` 10 pages, 0 warnings; `bun run check:pino` 4/4.
- **S11 0.4.0 performance, memory-model, roadmap & README refresh** (`d97d671`, Neon Low, fresh worktree; clean first pass): updated `README.md`, `index.astro`, `performance.astro`, `status.astro`, and `Header.astro` with the `2026-11-27` (`e3f2c31`) benchmark numbers, `-O3`/`-flto`, Peak RSS (`4.17–6.69 MB`), binary sizes (`139–220 KB`), `53 ms` NativeAOT VM startup, 0.5 Perceus RC + reclaimed slab allocator memory model (no automatic arenas; explicit `@@Arena` later), and deferred `/play/` from the header and home CTA.
  - Router verification: `bun run build` 10 pages (confirmed `2026-11-27` / `e3f2c31` rendered in `dist/performance/index.html`; only warning is the pre-existing missing `public/fonts/NordwandMono-*.woff2` to fix in S09); `bun run check:pino` 4/4; exact 5-file scope.
- **S09 launch prep (SEO, OG card, fonts)** (router): restored `public/fonts/NordwandMono-*.woff2` and licenses; added `site: "https://pino-lang.vercel.app"` to `astro.config.mjs`, Open Graph + Twitter Card + canonical tags to `BaseLayout.astro`, and a `1200×630` `public/og.png` social card.

- **Satoshi's license** (`public/fonts/LICENSE-SATOSHI.txt`) allows self-hosting on our own site but forbids redistributing the files, subsetting them or converting them. The repo is public, so S02 gitignores `Satoshi-*.woff2`. How the deploy gets the files is open (owner).

## Dependencies on the compiler side

- **Playground:** `Pino.Wasm` landed (070); its API is in HANDOFF.md (2026-11-24).
- **Install pages:** 075 landed; corrections in the 088/090 entry (TinyCC bundled on Windows only).
- **Benchmarks:** update the pinned sweep in `src/lib/benchmarks.ts` together with the release copy. The measured commit `56c41af` predates the v0.5.0 version string.
- **Guide pages:** five chapters ordered by `docs/guide/README.md`. Sätteri rewrites links and omits redundant Markdown navigation in the HTML output.
