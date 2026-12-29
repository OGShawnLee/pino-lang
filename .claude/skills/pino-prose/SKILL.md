---
name: pino-prose
description: Enforces calm, natural, human-written prose for Pino Lang guides, README, and website copy in both Spanish and English. Eliminates AI writing patterns (excessive bolding, bullet sprawl, numbered headings, horizontal dividers, H4+ headings, spec-ID leakage, and rushed tutorials).
---

# Pino Prose — Human, Patient & Accessible Technical Writing

Write like a thoughtful human teacher and engineer who genuinely wants the reader to understand and enjoy Pino, whether this is their first programming language or their fifth. Never produce walls of bullet points, bold-highlighted lead-ins, robotic templates, or spec-manual jargon.

## Structural Rules (Strict)

- **Heading hierarchy limited to H1, H2, and H3:** Use `#` for the page title, `##` for major sections, and `###` only when a subsection is genuinely needed. Never use `####` or deeper headings.
- **No numbered headings:** Write natural titles such as `## Guardar datos con nombre` or `## Saving values with names`, never `## 1. Guardar datos` or `### 2.1 Variables`.
- **No horizontal dividers:** Never place `---` between sections or under the header.
- **Short, breathing pages:** Keep each chapter focused on one clear idea. Cut repetition, restatements, and filler ruthlessly.

## Anti-AI-Slop Rules (Strict)

- **Paragraphs over lists:** Default to calm, cohesive paragraphs of 2 to 4 sentences. Convert narrative bullet points, nested sub-bullets, and numbered pseudo-paragraphs into continuous prose. Use a short list or compact table only when items are genuinely discrete (for example, 3 CLI commands or a short table of chapters), never as a crutch to explain concepts.
- **Minimal bolding:** Eliminate bold lead-ins (`**Concept:** explanation...`) and mid-sentence bolding of phrases or numbers. Narrative paragraphs must read as clean plain text. Reserve `**bold**` strictly for table headers or rare essential UI labels.
- **Zero decorative callouts or emojis:** Never use blockquotes (`>`), GitHub alerts (`[!NOTE]`, `[!TIP]`, `[!IMPORTANT]`), emojis, or Mermaid diagrams in guides or site copy.
- **Zero robotic filler:** Cut hype and AI throat-clearing ("In today's modern landscape...", "Unlock the power of...", "It is important to note that...", "Seamlessly...", "Blazingly fast...", "De forma integral...").
- **Zero internal compiler or spec leakage:** Never put internal spec IDs (`D-163`, `STRUCT-E13`, `VECLIB-28`, `*Spec: ...*`) or internal compiler names (`PIR`, `CEmitter`, `NativeDeps`, `Perceus FBIP`) in beginner guides or marketing copy. Link once to the spec if needed; keep the prose for humans.

## Code & Pedagogy Rules for Pino Guides

- **Inline code and short runnable blocks only:** Use backticks strictly for actual Pino syntax, commands, or filenames (`val`, `var`, `println`, `pino run main.pino`). Keep each ```` ```pino ```` block short (4 to 12 lines), self-contained, and verified against the native `pino` compiler via `<!-- check: ok -->` (or `<!-- check: fail PNxxxx -->` when intentionally showing a helpful compiler error).
- **One idea per section, slow and patient:** Introduce one concept at a time. Before showing code, explain in plain everyday words what problem it solves. After showing code, walk through what happened in plain language without assuming the reader already knows what a type, integer, or parameter is.
- **Everyday examples:** Use warm, relatable examples (a recipe, a game score, a playlist, a task list, a tiny weather note) instead of dry textbook abstractions like `Bank::Account` or `Foo::bar`.
- **Spanish-first accessibility for non-English readers (`docs/guide/es/`):** Write Spanish chapters natively in natural, warm Spanish (never stiff machine translation from English). The first time an English keyword appears (`val`, `var`, `fn`, `if`, `else`, `for`, `while`, `return`, `struct`, `match`), briefly explain in plain Spanish what the word means so a reader who does not speak English never feels locked out.
- **Warm, never cutesy:** Match Pino's tone: honest, grounded, clear, and welcoming.

## Quick Verification Checklist

Before finishing any guide page, README section, or site copy under this skill, verify that:

1. Horizontal rules (`---`) count is `0`.
2. H4+ (`####`) count is `0`.
3. Numbered headings (`^#{1,3}\s+\d+`) count is `0`.
4. Blockquotes (`^>`), GitHub alerts (`\[!`), and emojis count is `0`.
5. Internal spec IDs (`D-\d{3}`, `[A-Z]{3,}-E?\d+`) count is `0`.
6. Narrative bold markers (`**`) are `0` outside minimal table headers.
7. Every section reads as calm, plain paragraphs with short, verified ```` ```pino ```` examples that pass native `pino`.
