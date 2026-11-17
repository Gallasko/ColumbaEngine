# Writer visuals Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Figures for the `<!-- visual: … -->` markers of a chapter: candidates drawn as SVG in
PgScript (bar, line, flow), Claude-written SVG when no kind fits or as a fallback, a file as the
last fallback; picked in the Writer, seen in the preview, published by stitch.

**Architecture:** The `article` tool draws and stores figures (`visuals/<id>/`) and runs Claude;
the Writer shows a Figures card and runs the commands; the site's dev preview shows candidates and
choices; stitch inlines the chosen figure.

**Tech Stack:** PgScript (`release/PgCompilerBootstrap`), C++ engine natives (`test_compiler`),
the Writer (C++, `test_writer`), AstroTest (Node tests, `npm test`).

**Spec:** `/docs/superpowers/specs/2026-11-17-writer-visuals-design.md`

## Global Constraints

- Branch `Chronicle` in `/home/corse/Documents/PgEngine`; `make -j4 <target>` in `/release`, never
  bare `-j`; stage only this plan's files; never commit `scripts/generate_pass_docs.py`; no stash;
  commit, never push. AstroTest: commit on `main`, never push or deploy, never touch its `writer/`.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Tool tests: `release/PgCompilerBootstrap tools/writer/test/run.pg [group]` (fake claude only).
- App checks only on the scratch site, `timeout -s KILL`, the script `quit` step, never `pkill`
  Writer.
- "Claude reads and answers, the tool writes every file"; the drawing is PgScript; what PgScript
  lacks is added to the engine as natives with tests, never worked around.
- SVG: a `viewBox`, no width/height, `role="img"`, `<title>` = alt, classes only (no colours or
  fonts), and **no empty line** anywhere (a blank line ends a Markdown HTML block).
- Figures only from markers of `chapters/NN.md`; a marker is matched to its figure by its text.
- Fake-claude step names are lowercase letters only: `visual`, `visualsvg`.

## Review Focus

1. Labels with `<`, `&`, `"`, `é` in titles, categories, node labels: escaped, the SVG well formed
   (T2 `escapes labels`, T3 `escapes node labels`).
2. Chart data at the edges: all zero, negative values, one category, all equal, a log axis given
   a 0: an axis that makes sense, never a division by zero; log with a value ≤ 0 refused with why
   (T2 `edge data`).
3. A flow with a cycle, a node with no edge, an edge to itself: laid out, no endless loop
   (T3 `cycles and loners`).
4. Claude's SVG with `<script>`, `onload=`, `href="http…"`, `xlink:href`, `<foreignObject>`, two
   roots or none: cleaned or refused (T5 `cleans svg`).
5. A marker reworded after its figure was made: the figure is no longer used (stitch leaves the
   marker and says so; the card says "no figure for this marker yet") (T4 `reworded marker`,
   T6 `stitch leaves an unlinked marker`).

---

### Task 1: Engine natives: formatNumber, log10, sort

**Files:** Modify `/src/Engine/Helpers/stringmodule.h`, `/src/Engine/Helpers/mathmodule.h`,
`/src/Engine/Helpers/algorithmmodule.h`; Create `/test/pgcompiler/unit/test_number_natives.cc`;
Modify `/CMakeLists.txt` (test_compiler sources).

**Interfaces — Produces (PgScript):**
- `formatNumber(x, decimals) -> string`: x int or float, at most `decimals` digits after the
  point, trailing zeros and a bare point removed, `-0` printed `0`.
- `log10(x) -> float` (math).
- `sort(list) -> list`: in place, ascending, all numbers or all strings (else a runtime error),
  returns the list.

- [ ] **Step 1: Failing tests** in `test_number_natives.cc` (model: `test_os_module.cc`'s `run`):
  `formatNumber(2.5, 2)` → `"2.5"`, `(117.0, 2)` → `"117"`, `(0.333333, 2)` → `"0.33"`,
  `(1594, 0)` → `"1594"`, `(-0.001, 2)` → `"0"`, `(1.005, 1)` → `"1"`; `log10(1000)` → 3.0,
  `log10(0.01)` → -2.0; `sort([3, 1, 2])` → `[1, 2, 3]`, `sort(["b", "a"])` → `["a", "b"]`,
  `sort([1, "a"])` → a runtime error.
- [ ] **Step 2: Run** `make -j4 test_compiler && ./test_compiler --gtest_filter='NumberNatives*'`
  — Expected: FAIL (undefined globals).
- [ ] **Step 3: Implement** the three natives.
- [ ] **Step 4: Run** the filter, then `./test_compiler` whole and `make -j4 PgCompilerBootstrap`
  — Expected: all pass.
- [ ] **Step 5: Commit** `PgScript: formatNumber, log10, sort`.

### Task 2: SVG writing and the bar and line charts

**Files:** Create `/tools/writer/lib/svg.pg`, `/tools/writer/lib/charts.pg`,
`/tools/writer/test/t_charts.pg` (group `charts`); Modify `run.pg`, `article.pg` (imports).

**Interfaces — Produces:**
- `svgEscape(text) -> string`; `svgOpen(width, height, alt) -> string` (root with viewBox,
  `role="img"`, `<title>`); `svgText(x, y, text, cls, anchor) -> string`; `svgRect`, `svgLine`,
  `svgPath` (`cls` always, no colour); `svgClose() -> "</svg>"`. Elements joined with `"\n"`.
- `checkDescription(d) -> string | none` (why it does not fit its kind; none when it does) for
  `bar`, `line`, `flow` (flow's check lives in T3, called from here).
- `drawBar(d) -> string`, `drawLine(d) -> string`: classes `fig-axis`, `fig-grid`, `fig-label`,
  `fig-value`, `fig-bar s1..s4`, `fig-line s1..s4`, `fig-dot s1..s4`, `fig-legend`.
- `niceTicks(min, max, count) -> [number]` (round steps 1, 2, 5 × 10^k, include 0 when the data
  crosses or touches it).
- `numbersOf(d) -> [number]` (every number in a chart's data, for the facts check in T4).

- [ ] **Step 1: Failing tests:** `niceTicks(0, 1594, 5)` → `[0, 500, 1000, 1500, 2000]`;
  `niceTicks(117, 117, 5)` holds 117 inside; a bar description (2 categories, 2 series, unit
  "ms") → contains 4 `class="fig-bar`, both category labels, a legend with both names, a
  `viewBox`, `<title>`, no `fill=` / `stroke=` attribute, no `"\n\n"`; `horizontal: true` draws
  the bars sideways (bars' `width` varies, not `height`); line with x strings and 2 series → 2
  `fig-line` paths; `escapes labels`: a category `a<b & "c" é` → `a&lt;b &amp; &quot;c&quot; é`;
  `edge data`: all zero, negative values, one category, `y.log` with a 0 →
  `checkDescription` says why; checks: series of unequal length, a missing key → a reason.
- [ ] **Step 2: Run** group `charts` — Expected: FAIL.
- [ ] **Step 3: Implement.** Label widths by a per-character estimate (0.6 em, narrower for
  `il.,:;|`, wider for `MW`), numbers printed with `formatNumber`.
- [ ] **Step 4: Run** group, then the whole suite — Expected: pass.
- [ ] **Step 5: Commit** `Writer tool: SVG bar and line charts in PgScript`.

### Task 3: The flow diagram

**Files:** Create `/tools/writer/lib/flow.pg`, `/tools/writer/test/t_flow.pg` (group `flow`).

**Interfaces — Produces:** `checkFlow(d) -> string | none`; `drawFlow(d) -> string` (classes
`fig-node`, `fig-node-text`, `fig-note`, `fig-edge`, `fig-edge-label`, an arrowhead `<marker>`
with `id` `fig-arrow-<hash of the description>` so two figures on a page never share an id);
`flowLayers(d) -> [[nodeId]]`.

- [ ] **Step 1: Failing tests:** a pipeline of 4 nodes, `direction: "right"` → 4 layers, nodes'
  x increasing; `"down"` → y increasing; a branch (a→b, a→c, b→d, c→d) → 3 layers with b and c
  together; `cycles and loners` (a→b→a, a lone node, x→x) → every node placed once, returns;
  an edge to an unknown node → `checkFlow` says which; `escapes node labels`.
- [ ] **Step 2: Run** group `flow` — Expected: FAIL.
- [ ] **Step 3: Implement:** layer = longest path from a source, ignoring edges that close a
  cycle (DFS order); in-layer order by the first parent's position; arrows from box edge to box
  edge (straight; an edge back or across layers bends once).
- [ ] **Step 4: Run** group and suite — Expected: pass.
- [ ] **Step 5: Commit** `Writer tool: SVG flow diagrams in PgScript`.

### Task 4: Figures, rounds and picks

**Files:** Create `/tools/writer/lib/visuals.pg`, `/tools/writer/prompts/visual.md`,
`/tools/writer/test/t_visuals.pg` (group `visuals`), `test/replies/visual.json`,
`visual-none.json`; Modify `article.pg`, `lib/state.pg`, `lib/history.pg` (track
`visuals/<id>/<n>.json`), `defaults/config.json` (`visual`, `visualsvg`: `sonnet`), README.

**Interfaces — Produces:**
- `visualMarkers(text) -> [string]` (each marker's text, in order, trimmed; a marker may span
  lines).
- `figureDir(config, slug, id)`; `loadFigure`/`saveFigure` (`figure.json` as the spec says);
  `findFigure(config, slug, n, marker) -> figure | none`; `figureTarget(config, slug, args) ->
  {figure, n, marker}` (args: `<id>` or `<n> --marker "<text>"`; makes the folder and id
  `NN-k`, k the next free, when the marker has none).
- `article visual <slug> <n> [--marker "<text>"] [--again "note"]`; `article visual-pick <slug>
  <target> <k>`; `article visual-draw <slug> <target>`.
- Round schema (step `visual`): `{fits, why, candidates}`; candidates are descriptions when
  `fits`, else `{svg, caption, alt}` (cleaned by T5's `cleanSvg`; until T5 lands, the round keeps
  them as they are and T5 adds the cleaning).
- Per candidate flags: `numbers not in the chapter: …` (numbers of `numbersOf` not found, as
  printed by `formatNumber` or as written, in the facts line, `chapters/NN.md` or `code/NN.md`).
- `state --json` chapters gain `figures: [{id, marker, chosen, candidates: [{n, kind, source,
  flags}]}]` (figures whose marker is in the kept file now); `markers` no longer counts a visual
  marker with a chosen figure.
- History: `visual` (prompt, model, fits, why, candidates, refused), `visual-pick`,
  `visual-draw`; `visuals/<id>/<n>.json` tracked (hand edits are `edit` events).

- [ ] **Step 1: Failing tests** (kept chapter 1 with two markers; `visual.json`: 3 candidates, a
  bar with a number not in the facts, a line, and a flow with an unknown edge; `visual-none.json`:
  `fits: false`, 2 SVGs): `visual` makes `visuals/01-1/` and `01-2/` with `figure.json`, `1.svg`,
  `2.svg`, the refused one recorded with why; the flag on the bar; `--marker` makes one only;
  `--again "as a line"` puts the note in the prompt and replaces the candidates (round 2);
  `visual-pick` sets `chosen`; `state` shows the figures and one marker fewer; a hand edit of
  `1.json` + `visual-draw` redraws `1.svg`; a broken edit keeps the old `1.svg` and exits 1 with
  why; `fits: false` → candidates `source: "claude"`; `reworded marker`: after the marker's text
  changes, `state` shows no figure for it and `visual` makes a new id.
- [ ] **Step 2: Run** group `visuals` — Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** group and suite — Expected: pass.
- [ ] **Step 5: Commit** `Writer tool: figures for the visual markers, rounds and picks`.

### Task 5: The fallbacks: Claude's SVG and a file

**Files:** Modify `/tools/writer/lib/visuals.pg`; Create `/tools/writer/test/replies/visualsvg.json`,
`/tools/writer/test/t_fallbacks.pg` (group `fallbacks`); README.

**Interfaces — Produces:** `cleanSvg(text) -> {svg, problem}` (one `<svg>` root kept; removes
`<script>…</script>`, `<foreignObject>…</foreignObject>`, `on*=` attributes, `href`/`xlink:href`
not starting with `#`; `fill`/`stroke` of black → `class` `fig-ink`, of white → `fig-paper`;
width/height removed, viewBox kept or made from them; empty lines removed); `article
visual-claude <slug> <target> ["note"]` (step `visualsvg`); `article visual-file <slug> <target>
<path>` (`.svg` cleaned; `.png .jpg .jpeg .webp` copied as `<k>.<ext>`). Each adds a candidate;
history `visual-claude`, `visual-file`.

- [ ] **Step 1: Failing tests:** `cleans svg` (each removal above, two roots → the first, none →
  problem); `visual-claude` on a marker with no figure yet makes `01-1` with candidate 1
  `source: "claude"`; on one with candidates adds the next number; `visual-file` with a `.png`
  and with an `.svg`; a `.gif` refused.
- [ ] **Step 2: Run** group `fallbacks` — Expected: FAIL.
- [ ] **Step 3: Implement**, and clean T4's `fits: false` candidates with `cleanSvg`.
- [ ] **Step 4: Run** group and suite — Expected: pass.
- [ ] **Step 5: Commit** `Writer tool: Claude's SVG and a file as figure fallbacks`.

### Task 6: Stitch and the site

**Files:** Modify `/tools/writer/lib/steps_publish.pg`, `/tools/writer/test/t_stitch.pg`;
AstroTest: `src/lib/writer/preview.js`, `src/preview/preview.astro`, `src/styles/prose.css`,
`test/writer/preview.test.js`.

**Interfaces:**
- Tool: `figureHtml(config, slug, figure) -> string` (`<figure class="article-figure">` + SVG or
  `<img src="/blog/<slug>/<id>.<ext>" alt="…">` + `<figcaption>`; no empty line); stitch puts it
  in place of the linked marker, copies rasters to `<site>/public/blog/<slug>/`, and adds a
  finding per marker left.
- Site: `buildPreview` chapters gain `figures` (read from `visuals/`, rasters as data URIs);
  `renderChapter(processor, markdown, figures)` puts the chosen figure, or the candidates (a
  `.figure-candidates` row, each headed `n · kind` and its flags), or the note.
- `prose.css`: `.article-figure`, the `fig-*` classes, `--fig-1..4` for light and dark.

- [ ] **Step 1: Failing tests:** tool: stitch with a chosen bar → the post holds `<figure` and
  the SVG and no marker; `stitch leaves an unlinked marker` → marker kept, a finding; a raster
  chosen → copied to `public/blog/<slug>/01-1.png` and an `<img`. Site (node): chosen figure
  rendered in place; candidates rendered with their numbers; a marker with no figure → the note;
  a figure whose SVG holds a blank line is still one block (the HTML has no stray `<p>` inside
  the figure).
- [ ] **Step 2: Run** `release/PgCompilerBootstrap tools/writer/test/run.pg stitch` and
  `npm test` in AstroTest — Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** both suites whole — Expected: pass.
- [ ] **Step 5: Commit** in each repo: `Writer: figures stitched into the article` and
  `Writer preview: figures, candidates and their styles`.

### Task 7: The Writer's Figures card

**Files:** Modify `/examples/Writer/model/state.h/.cpp`, `/examples/Writer/model/files.h/.cpp`
(`FileKind::Figure`), `/examples/Writer/ui/consoleview.cpp`, `writerview.h/.cpp`,
`articleview.cpp`; Test `/test/writer/state.cc`, `/test/writer/files.cc`,
`/test/writer/console.cc`.

**Interfaces — Produces:** `struct FigureCandidate { int n; std::string kind, source;
std::vector<std::string> flags; }`, `struct Figure { std::string id, marker; int chosen = 0;
std::vector<FigureCandidate> candidates; }`, `Chapter.figures`;
`std::optional<std::string> markerAt(const std::vector<std::string>& lines, size_t line)` (the
visual marker the line is in, by its text, the same trim as the tool's);
`const Figure* figureFor(const Chapter&, const std::string& marker)`; `articleFiles` lists each
`pgscript` candidate's `visuals/<id>/<n>.json` under its chapter as `FileKind::Figure`
(editable).

Behaviour: the card shows when the cursor is in a marker of `chapters/NN.md` and no proposal is
pending: the marker, its candidates (`n · kind`, flags, `chosen`), Make / Again (the console input
as the note, emptied when it runs), Pick n, Claude's SVG (the input as the note), a path field and
Use a file; busy → off. Saving a `FileKind::Figure` runs `visual-draw` when idle.

- [ ] **Step 1: Failing tests:** `ParsesFigures`, `MarkerAtFindsTheMarkerAroundTheLine` (one line,
  over three lines, none), `FigureForMatchesByText`, `ListsFigureDescriptions`.
- [ ] **Step 2: Run** `make -j4 test_writer && ./test_writer` — Expected: FAIL to build.
- [ ] **Step 3: Implement** the model, then the card and the save hook.
- [ ] **Step 4: Run** `./test_writer`; then a script on the scratch site (a kept chapter with a
  marker; slow-claude → fake): cursor on the marker, Make, wait, screenshot (card with 2
  candidates), Pick 2, screenshot; Claude's SVG; `figure.json` and the history checked by `sh`;
  the scratch site restored after.
- [ ] **Step 5: Run** all suites (`test_writer`, tool, `t1` from `/release`, `test_compiler`),
  **commit** `Writer: the Figures card`.
