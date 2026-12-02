# Writer support for plans: doc preview, an article from a plan, richer figures

**Date:** 2026-12-02. **Status:** design, waiting for the user's answers (end of this file).
**Follows:** option B for plans (2026-12-02): plans stay Markdown in `/docs/superpowers/plans/`,
with figures drawn by the Writer's PgScript libraries, a worked example carried end to end, and
code per interface. First plans written this way: `/docs/superpowers/plans/2026-12-01-typed-natives-phase3-cpp.md`
(figures in `/docs/superpowers/plans/figures/typed-natives-phase3/`) and
`/docs/superpowers/plans/2026-12-02-native-specs.md`.

---

## 1. Intent

Plans are now meant to be read twice. First by the user, reviewing before anything is built.
Then, once built, as the seed of an article. Three things stand in the way today:

| Problem | What the user sees |
|---|---|
| A plan reads in a text editor or VS Code's preview. | The figures show, but not in the site's look, not in dark mode, and nothing tells when they are stale. |
| Turning a built plan into an article starts from nothing. | `article idea "title"` takes a title and notes. The plan, its spec, its commits and its figures are not handed over. |
| Every figure is boxes and arrows (`flow.pg`). | The user's feedback today: "the visual could be a bit better at explaining and could be more than just boxes and arrows". A chain of boxes says *what follows what*. It does not show *what a value looks like*, *which text becomes which value*, or *which line of code does the work*. |

This design covers the three parts. It builds nothing.

## 2. Goals and non-goals

| Goals | Non-goals |
|---|---|
| G1. Preview any doc under `/docs/superpowers/` (plan or spec) in the site's look, figures inline, light and dark. | Editing docs in the Writer (open question Q1). Docs are written by Claude sessions and the user's editor. |
| G2. The preview follows the file: a saved doc or a redrawn figure shows without a reload, as the article preview does. | A console (`article ask`) about a doc. The console stays per article. |
| G3. `article idea --from <doc>` starts an article from a plan, with its spec, commits and figures as sources. | An article written from a plan with no Claude step. A plan teaches an implementer, an article a reader: the `plan` step still makes the article's plan. |
| G4. A plan's figures can become the article's figures, without drawing them again. | Moving the Writer's state from JSON to `.sz`. It is what it is, and nothing here needs it. |
| G5. Five new figure kinds drawn in PgScript: `layout`, `mapping`, `code`, `decision`, `pair`. Each usable in plans and in articles. | A general diagram language. Each kind has one job and a small description. |
| G6. Fix `flow.pg`'s gap bug in "down" layouts. | Rewriting the phase 3 plan's figures in this work (open question Q4). |

## 3. How the Writer works today (the parts that matter)

### 3.1 Figures

| Piece | Where | What it does |
|---|---|---|
| SVG helpers | `/tools/writer/lib/svg.pg:30` `svgOpen`, `:41` `svgText`, `:75` `textWidth` | Elements with classes only (the site's CSS gives colours). `textWidth` estimates a proportional font per character. There is no monospace estimate. |
| Flow diagrams | `/tools/writer/lib/flow.pg:113` `flowLayers`, `:213` `flowLayout`, `:346` `drawFlow` | Longest-path layers, nodes with a label and a one-line note, edges with an optional label. |
| The gap bug | `/tools/writer/lib/flow.pg:318-329` `layerGap` | The gap between layers is the widest edge label's **width** + 40, in both directions. In a "down" layout the gap is vertical, so a width is the wrong measure. Measured today: three nodes down, one 40-character label: gap 289 px and height 708 px; without the label: gap 60 px and height 250 px. |
| Charts | `/tools/writer/lib/charts.pg:57` `checkDescription`, `:262` `drawBar`, `:404` `drawLine` | `checkDescription` is the one check for every kind (`bar`, `line`, else `flow`). |
| Kind dispatch | `/tools/writer/lib/visuals.pg:490` `drawDescription` | `bar`, `line`, else `flow`. It lives in `visuals.pg`, which needs the article's config, so a plan's `figures.pg` cannot use it. |
| Standalone styles | `/tools/writer/lib/figurefix.pg:12` `FIGURE_CSS` | The figure classes in light colours, for an SVG read outside the site. The site's own copy is `/home/corse/Documents/AstroTest/src/styles/prose.css:193-254` (light and dark). |
| Claude's menu | `/tools/writer/prompts/visual.md:10-25` | The kinds Claude may describe for an article's marker. When none fits ("memory laid out, a stack of frames…"), Claude writes the SVG by hand. |
| A plan's figures | `/docs/superpowers/plans/figures/typed-natives-phase3/figures.pg:17` `standalone`, `:23` `draw` | Imports `util`, `svg`, `charts`, `flow`, `figurefix`; `draw(name, d)` checks a flow, puts `FIGURE_CSS` in a `<style>` and writes `<name>.svg`. The same two functions are copied in `/docs/superpowers/plans/figures/native-specs/figures.pg`. Flow only. |

The library rule (`/tools/writer/lib/util.pg:2-3`): a library imports native modules only, never
another library. The program imports them all, in order.

### 3.2 Ideas and plans

| Piece | Where | What it does |
|---|---|---|
| `article idea "t" ["notes"]` | `/tools/writer/article.pg:96`, `/tools/writer/lib/ideas.pg:383` `commandIdea` | An accepted idea with a title and notes; `sources` empty. |
| An idea's fields | `/tools/writer/lib/ideas.pg:40` `addIdea` | `id, title, question, why, sources, theme, status, created, slug, hint, notes`. |
| `article plan <id>` | `/tools/writer/lib/steps_plan.pg:38` `commandPlan` | Fills `/tools/writer/prompts/plan.md` with the idea; `sources` become a list (`:67-70`); Claude reads them with Read/Grep/Glob in the engine and the notes folder. |

### 3.3 The preview and the app

| Piece | Where | What it does |
|---|---|---|
| The route | AstroTest `/src/integrations/writer-preview.mjs:16` | `/preview/[slug]`, injected under `astro dev` only, so it is never deployed. |
| The watcher | same file, `:19-33` | Watches `writer/articles/`, sends the custom HMR event `writer-preview:change` 120 ms after a burst. |
| The page | AstroTest `/src/preview/preview.astro`, `/src/lib/writer/preview.js:125` `buildPreview` | Renders the plan's chapters with the blog's own Markdown processor and look; the page fetches itself on the event and swaps `#writer-preview` in place. |
| The launcher | `/examples/Writer/model/preview.h:16` `PreviewLauncher` | Starts `npm run dev` in the site when nothing answers on 4321, then opens the browser. |
| The URL | `/examples/Writer/model/files.cpp:114` `previewUrl` | `http://localhost:4321/preview/<slug>/`. |
| Home's tabs | `/examples/Writer/ui/writerview.h:82-83` `Mode`, `Tab`; `/examples/Writer/ui/writerview.cpp:557` | Articles and Ideas. Each tab's rows come from the tool's JSON (`article articles --json`, `article ideas list --json`). |

---

## 4. Part 1: previewing a doc

### 4.1 Approaches

| | Approach | Gains | Costs |
|---|---|---|---|
| A | **A second dev-only route in the site**, `/preview/doc/<path>`, beside the article preview. The Writer's Home gets a Docs tab that opens it. | The site's look and dark theme; the blog's Markdown processor (GFM tables, task lists, the HTML tables plans use); the in-place swap already written; the launcher already starts the server. | JavaScript in the site repo, as the article preview already is. Needs `astro dev` running (the Writer starts it). |
| B | **PgScript writes a static HTML page** (`article doc-html <path>`), figures inlined. | No server. | PgScript has no Markdown renderer: write one (large) or load one from a CDN (not the site's look). No live update. |
| C | **Nothing in the Writer**: VS Code's preview shows `![](figures/x.svg)` already. | Free. | No site look, no dark theme, no stale-figure warning, and the Writer does not know docs exist (needed by part 2). |

**Recommended: A.** It reuses everything the article preview has, and the Docs tab it needs is
also where part 2's "Article from this" button goes.

### 4.2 Design

**What a doc's figure looks like in Markdown.** Plans keep the plain image syntax. The image's
title, when there is one, is the caption:

```markdown
![a list's Value, its vector and its elements (screen-reader text)](figures/typed-natives-phase3/list-layout.svg "Reading xs[i] in a stable walk: one load")
```

**The site side** (AstroTest; dev only, never deployed):

| File | Change |
|---|---|
| `/src/integrations/writer-preview.mjs` | Inject `/preview/doc/[...path]` → `/src/preview/doc.astro`. Read `engine` from `writer/config.json`. Watch `<engine>/docs/superpowers/` too, sending the same `writer-preview:change` event. |
| `/src/lib/writer/docpreview.js` (new) | `buildDocPreview(engineDir, relPath)`: `relPath` must match `^docs/superpowers/[a-z0-9/._-]+\.md$` and contain no `..` (else 404). Reads the file. Each `![alt](rel.svg "caption")` whose file exists becomes `<figure class="article-figure">` + the SVG inline + `<figcaption>`. A missing SVG becomes a visible note (`figure not drawn: rel.svg`). A PNG stays an `<img>` served by the route. |
| `/src/preview/doc.astro` (new) | As `preview.astro`: the Layout, `ArticleBody`, the Markdown processor, the same in-place swap script. A bar above the doc: its path, its date, and "figures older than their figures.pg" when that is so. |

**Inline SVG and the standalone style.** A plan's SVG carries `FIGURE_CSS` in a `<style>` so it
reads outside the site. Inlined in the page, that `<style>` would set `:root` and break dark
mode. The shared figure library (part 3, `lib/docfig.pg`) writes it as
`<style class="fig-standalone">`, and the preview drops that element before inlining. Figures
drawn before that are redrawn once (`article doc-figures`, below).

**The tool side** (PgScript, `/tools/writer/lib/docs.pg`, new):

| Command | What it does |
|---|---|
| `article docs [--json]` | Every `.md` under `<engine>/docs/superpowers/plans/` and `specs/`, newest first by the date in its name. For each: `path`, `title` (its `# ` line), `date`, `kind` (plan or spec), `figures` (the SVGs its images name), `stale` (a `figures.pg` newer than one of its SVGs, or an SVG missing), `idea` (the id of an idea made from it, or none). |
| `article doc-figures <path>` | Runs, from the engine's root, every `figures.pg` in the folders the doc's images name (`release/PgCompilerBootstrap <figures.pg>`). Prints what each wrote; a runtime error printed fails the command (the engine exits 0 on one). |

**The app side** (`/examples/Writer/`):

| Piece | Change |
|---|---|
| `ui/writerview.h` `Tab` | A third value, `Docs`. |
| `model/state.h` | `struct DocEntry { std::string path, title, date, kind; int figures; bool stale; int idea; }` and `parseDocs(json)`. |
| `ui/docsview.cpp` (new) | The Docs tab: a filter field (plans, specs, all) and one row per doc: its title and date, "stale figures" when so, and three buttons: **Preview** (`preview->open(docPreviewUrl(path))`), **Redraw figures** (runs `article doc-figures <path>`), **Article from this** (part 2; "Idea 14" once made, which opens the Ideas tab on it). |
| `model/files.cpp` | `docPreviewUrl(path)`: `http://localhost:4321/preview/doc/<path>`. |

No editing: a doc is never opened in the Writer's editor (Q1).

---

## 5. Part 2: an article from a plan

### 5.1 Approaches

| | Approach | Gains | Costs |
|---|---|---|---|
| A | **An idea seeded from the doc.** `article idea --from <doc>` makes an accepted idea whose `sources` are the plan, its spec, its commits and its figure scripts. `article plan <id>` runs as today. | Small. No new step; Claude reads the real material. | The plan's figures are drawn again from words. |
| B | **A, plus the figures handed over.** The plan prompt lists the doc's figures. A chapter's `visual` may name one, and `article visual` offers it as candidate 1, before Claude's. | The reviewed figures reach the article as they are, and stay editable as descriptions. | A way to read a figure's description out of `figures.pg` (below). Medium. |
| C | **A new step that turns a plan into an article's plan**, with its own prompt (stages of the worked example as chapters). | The article could follow the worked example closely. | A second `plan` step to keep in step with the first. It would also skip the teaching rules' work of choosing the reader and the question. |

**Recommended: B**, built as A first, then the hand-over.

### 5.2 Design

**`article idea --from <doc> ["notes"]`** (`/tools/writer/lib/ideas.pg`, beside `commandIdea`):

| Field | Taken from |
|---|---|
| `title` | The doc's `# ` line, without `: Implementation Plan` or `: design`. ("Typed natives, phase 3 (C++)") |
| `notes` | The `**Goal:**` paragraph, then the author's notes. |
| `from` (new) | `{doc, commits: [hash], figures: [folder]}`, kept on the idea and copied into the article's `record.json` by `plan`. |
| `sources` | The doc; the spec its `**Spec:**` line names; the "as built" section of that spec when there is one; each figure folder's `figures.pg`; each commit found (as `git show --stat <hash>`). |
| `status` | `accepted` (the author's own, as `article idea`). |

**Commits.** A plan lists each task's commit message (`- [ ] Commit: \`...\``). For each one,
`git log --fixed-strings --grep=<message> --format=%H` in the engine finds its hash. A plan with
none found is not built yet: the idea is still made, and the command says
`no commit of this plan found: the article would rest on the plan, not on what was built` (Q3).

**A doc made into an idea twice** is refused: `already idea 14`. `article docs` shows that id.

**The figures hand-over (B).**

1. **Reading a description from `figures.pg`.** Every plan figure goes through the shared
   library's `figure(name, d)` (part 3). Run with `--describe`, `figures.pg` writes nothing and
   prints one JSON line per figure: `{"name": "for-in", "d": {...}}`. The descriptions stay in
   `figures.pg`, the one place they are written; no description file is kept beside the SVGs.
2. **The plan prompt** (`/tools/writer/prompts/plan.md`) gets `{{docFigures}}`: one line per
   figure, `<folder>/<name>: <kind>, <caption or alt>`. A chapter's `visual` may say
   `plan figure typed-natives-phase3/for-in` instead of words.
3. **`article visual <slug> <n>`**, for a marker whose chapter names a plan figure: candidate 1
   is that figure's description, written as `1.json` and drawn, `source: "plan"`, flagged by the
   usual numbers check (`numberFlags`, `/tools/writer/lib/visuals.pg:472`). Claude's candidates
   follow it. Nothing else in the figure's life changes (pick, redraw, console).

---

## 6. Part 3: richer figures

### 6.1 Approaches

| | Approach | Gains | Costs |
|---|---|---|---|
| A | **New kinds in PgScript**, each a small description and a drawer, beside `flow` and the charts. | Drawn the same every time; reviewable as text; editable by the console; tested; the article step can use them too. | One drawer per kind, with its layout code. |
| B | **Claude draws each plan figure as hand-written SVG** (`visual-claude`'s route, checked on its picture). | Any figure at all. | Not reproducible; a change means redrawing; long SVG in reviews; a check pass per figure. |
| C | **Make `flow` richer** (node shapes, code in nodes, grouped boxes). | One kind to learn. | Still boxes and arrows: the user's complaint is the kind of picture, not its finish. |

**Recommended: A**, with B kept for the one-off figure no kind fits (as articles do today).

### 6.2 The kinds, and what each would do in the phase 3 plan

Picked for what engineering plans keep needing to show: how data is laid out, which input
becomes which output, which lines of code do the work, and which way a decision goes.

| Kind | Shows | Replaces or adds, in the phase 3 plan |
|---|---|---|
| `layout` | Memory or data laid out: rows of cells (bits, bytes or slots) with their fields named, and arrows from a cell to what it points at. Rows can be successive states. | **Adds** to the worked example and "What the generated code costs": a float, the int `14` and the list `data` as 64-bit Values (sign, quiet NaN, tag, payload), the list's vector and its elements. Shows why `AS_DOUBLE` is "a bit cast" and `walked.data[i]` "one load". **Adds** to Task 3: the stack after each of the five instructions (rows = steps), replacing the text block. |
| `mapping` | Two texts side by side, joined line range to line range, the rule on each link. | **Replaces** Task 1's `sz-parse` flow and its side-by-side table: `.sz` text left, the PgScript value right, one link per rule (a class → a table with `__className`; an attribute → its typed value; an unnamed child → `__items[k]`). **Replaces** Task 2's `typed-ast` chain: `sumSquares`'s source left, its `.sz` nodes right (line 5 → `Var`, line 6 → `ForIn` with `walk: stable`). |
| `code` | A code block with bands and brackets on line ranges, a note on each. | **Replaces** Task 5's `generator` chain: the worked example's `.cpp`, each region bracketed with the function that writes it (`internType` lines: `emitFile`; the declaration; `emitFunction`; `emitEntry`; the registration). **Replaces** Task 4's `helper` flow: `divI` with the inline fast path and the `noinline` slow path banded. |
| `decision` | A question, a branch per answer with its condition, and under each branch its outcome: a line of text or a whole figure (often `code`). | **Replaces** Task 6's `for-in` flow and its HTML table: "can the body resize a list that can be `xs`?", no → `stable` with its C++, yes → `resized` with its C++; Task 2's five `ForInWalks` cases listed under their branch. **Replaces** Task 1's `sz-stringify` and Task 3's `run` flows (found / not found). |
| `pair` | Two figures side by side (or one above the other), a step between them: before and after. | **Adds** to Task 6: a `layout` of `ListView{data, size}` pointing into the vector, before and after `xs.push(x)` moves the elements. Shows why only a stable walk may keep `data`. |
| `sequence` (second wave) | Actors in columns, calls and returns in order down the page. | Task 3's define → `OP_Native_Or_Closure` → `AotRegistry::find` → the call. Task 5's build could use it, but its flow is a real pipeline and reads well once the gap bug is fixed. |

Task 5's `build` and Task 7's planned bar chart stay as they are.

### 6.3 Shared pieces

| Piece | Where | What |
|---|---|---|
| Kind dispatch | `/tools/writer/lib/kinds.pg` (new; not named `figures` to keep it apart from the plans' `figures.pg`) | `checkFigure(d)` and `drawFigure(d)` for every kind, moved out of `charts.pg:57` and `visuals.pg:490`, which call them. Needs no config, so plans use it. |
| Plan figures | `/tools/writer/lib/docfig.pg` (new) | `figure(dir, name, d)`: checks, draws, adds `<style class="fig-standalone">` + `FIGURE_CSS`, writes `<dir>/<name>.svg`; under `--describe`, prints `{"name", "d"}` instead. Replaces the `standalone`/`draw` pair copied in both `figures.pg`. |
| Embedding | `/tools/writer/lib/svg.pg` | `svgEmbed(svg, x, y)`: a drawn figure's root `<svg>` turned into a nested `<svg x y width height viewBox>` (class and style dropped). `decision` and `pair` place whole figures this way, with no offset passed down to each drawer. |
| Monospace text | `/tools/writer/lib/svg.pg` | `monoWidth(text, size)`: characters × 0.6 em (a UTF-8 character counted once). `svgCode(x, y, text)`: a `<text class="fig-code" xml:space="preserve">`, so leading spaces are kept. |
| New classes | `FIGURE_CSS` (`figurefix.pg:12`) and AstroTest `prose.css`, light and dark | `fig-code` (monospace 12 px), `fig-cell`, `fig-cell-accent`, `fig-band sN` (a light fill of series N), `fig-bracket`, `fig-link`, `fig-panel` (a code panel's background). |
| Claude's menu | `/tools/writer/prompts/visual.md` | The new kinds listed with their descriptions, so articles get them too (Q2). |
| Program imports | each `figures.pg`, `article.pg`, the tests | Per the library rule: `util, svg, charts, flow, layout, mapping, code, decision, pair, kinds, figurefix, docfig`, in that order. `docfig.pg`'s header comment gives the list. |

**The flow fix.** In a "down" layout, `layerGap` uses the label's height: `max(60, 16 + 40)`.
Labels sit at the edge's middle, so neighbouring edges' labels may meet across: the node gap in
a layer (`FLOW_GAP_NODE`) grows to the widest label of the edges leaving that layer, + 16. The
"right" layout keeps today's rule. Test: the three-node case above stays under 300 px high with
its label.

### 6.4 The descriptions, with an example each

Every kind keeps the existing fields `kind`, `title`, `caption`, `alt`. Lines and ranges are
1-based. Colours are never given: `accent` and `s: 1..4` pick classes.

**`layout`.** A row is a label and cells; `unit` sets a cell's scale (`bit`: 6 px, `byte`: 18 px,
`slot`: 64 px), a cell is never narrower than its text. `numbered: true` writes the bit number
at each cell's high edge. A pointer goes from a cell (`row.k`, 0-based) to a cell.

```js
{kind: "layout", title: "Three Values, 64 bits each", unit: "bit", numbered: true,
 rows: [
   {id: "f", label: "1.0 (a float)", cells: [{w: 64, text: "the double itself: 0x3FF0000000000000"}]},
   {id: "i", label: "14 (an int)", cells: [
       {w: 1, text: "1", note: "sign: not counted"},
       {w: 13, text: "quiet NaN"},
       {w: 3, text: "000", note: "TAG_INT", accent: true},
       {w: 47, text: "14", note: "payload: a 47-bit int"}]},
   {id: "l", label: "data (a list)", cells: [
       {w: 1, text: "0", note: "counted"},
       {w: 13, text: "quiet NaN"},
       {w: 3, text: "111", note: "TAG_VECTOR", accent: true},
       {w: 47, text: "address", note: "the ObjVector"}]},
   {id: "v", label: "the ObjVector", unit: "slot", at: 30, cells: [
       {w: 1, text: "count", note: "the slot's header, address - 8"},
       {w: 1, text: "fields.begin"}, {w: 1, text: "fields.end"}, {w: 1, text: "fields.cap"}]},
   {id: "e", label: "its elements", unit: "slot", at: 30, cells: [
       {w: 1, text: "1.0"}, {w: 1, text: "2.0"}, {w: 1, text: "3.0"}]}],
 pointers: [{from: "l.3", to: "v.1"}, {from: "v.1", to: "e.0", label: "walked.data"}]}
```

```text
             63 62        50 49 47 46                        0
1.0 (float)  [ the double itself: 0x3FF0000000000000          ]
14 (int)     [1][ quiet NaN ][000][ 14                         ]
data (list)  [0][ quiet NaN ][111][ address ──┐                ]
                                              v
the ObjVector                  [count][fields.begin ─┐][fields.end][fields.cap]
                                                     v
its elements                                 [1.0][2.0][3.0]
```

(Bits from `/src/Engine/Compiler/value_nanbox.h:48-60`: `QNAN_MASK` bits 62–50, the tag bits
49–47, the payload bits 46–0; a refcounted tag has the sign bit clear.)

**`mapping`.** Two sides, each `lines` (shown as code when `code: true`). A link joins a range on
each side; its `label` goes in the gutter, labels stacked so they never meet. Each link bands its
two ranges in series colour `s` (1 to 4, in turn by default).

```js
{kind: "mapping", title: "sz.parse: each .sz line, the value it becomes",
 left: {title: ".sz text", code: true, lines: [
   "entity0: Entity {", "\tid: __PGSA int {42},", "\tTexture2DComponent {",
   "\t\topacity: __PGSA float {1.000000},", "\t}", "}"]},
 right: {title: "the PgScript value", code: true, lines: [
   "entity0: {", "  __className: \"Entity\",", "  id: 42,", "  __items: [{",
   "    __className: \"Texture2DComponent\",", "    opacity: 1.0 }]", "}"]},
 links: [
   {left: [1, 1], right: [1, 2], label: "a class: a table, its type in __className"},
   {left: [2, 2], right: [3, 3], label: "an attribute: its int, float, bool or string"},
   {left: [3, 5], right: [4, 6], label: "an unnamed child: appended to __items"}]}
```

```text
 .sz text                                       the PgScript value
┌──────────────────────────┐                   ┌──────────────────────────────┐
│▒entity0: Entity {        │──── a class ─────▶│▒entity0: {                   │
│                          │                   │▒  __className: "Entity",     │
│░  id: __PGSA int {42},   │── an attribute ──▶│░  id: 42,                    │
│▓  Texture2DComponent {   │── unnamed child ─▶│▓  __items: [{ ...            │
└──────────────────────────┘                   └──────────────────────────────┘
```

**`code`.** Lines, then marks: `band` (a light fill behind the lines), `bracket` (a bracket in the
right margin, its note beside it), `dim` (lines in muted ink). `from` numbers the first line
(a part of a longer file keeps its own line numbers). The code below is a sketch of Task 4's
shape, not its text.

```js
{kind: "code", title: "divI: the common case inline, the rest out of line", from: 1,
 lines: [
   "inline int64_t divI(VM* vm, int64_t a, int64_t b)", "{",
   "    if (b != 0)", "        return a / b;",
   "    return divideSlow(vm, a, b);", "}", "",
   "[[gnu::noinline]] int64_t divideSlow(VM* vm, int64_t a, int64_t b)", "{",
   "    return AS_INT(vm->divideValues(INT_VAL(a), INT_VAL(b)));", "}"],
 marks: [
   {lines: [3, 4], mark: "band", s: 2, note: "the hot path: plain C++, no frame"},
   {lines: [8, 11], mark: "bracket", note: "the VM's own function: same result, same error"}]}
```

**`decision`.** A question, then branches left to right. Each has `when` (the condition, on the
branch), `then` (the outcome, as a heading), and optionally `note` (a line) or `figure` (any
description, drawn under it through `svgEmbed`) and `cases` (short examples, one a line).

```js
{kind: "decision", title: "A for-in over a list, by its walk",
 question: "Can the body resize a list that can be xs?",
 branches: [
   {when: "no", then: "stable", note: "size and data read once",
    cases: ["var out = []; ... out.push(x)", "print(x)"],
    figure: {kind: "code", lines: [
      "const ListView walked(vm, xs.get());", "for (int64_t i = 0; i < walked.size; ++i)",
      "    const double x = AS_DOUBLE(walked.data[i]);"]}},
   {when: "yes: push, pop, xs[len] = v, a call that may", then: "resized", note: "size once, each read checked",
    cases: ["xs[0] = x", "var ys = xs; ys.push(x)", "drop(xs)"],
    figure: {kind: "code", lines: [
      "const int64_t size = length(vm, walkedRef.get());", "for (int64_t i = 0; i < size; ++i)",
      "    const double x = AS_DOUBLE(walkAt(vm, walkedRef.get(), i));"]}}]}
```

```text
              Can the body resize a list that can be xs?
                 ┌──────────────┴──────────────┐
                 no                 yes: push, pop, xs[len] = v, ...
              stable                         resized
      size and data read once        size once, each read checked
      ┌─────────────────────┐        ┌───────────────────────────┐
      │ const ListView ...  │        │ const int64_t size = ...  │
      └─────────────────────┘        └───────────────────────────┘
```

**`pair`.** Two figures and the step between them: `left` and `right`, each `{label, figure}`;
`step` is written on the arrow between; `direction` is `right` (default) or `down`.

```js
{kind: "pair", title: "Why only a stable walk keeps data", step: "xs.push(x) past the capacity",
 left: {label: "before", figure: {kind: "layout", unit: "slot", rows: [ ... ListView → elements ... ]}},
 right: {label: "after", figure: {kind: "layout", unit: "slot", rows: [ ... ListView → freed block ... ]}}}
```

**`sequence`** (second wave): `actors: [{id, label}]`, `steps: [{from, to, label, reply: bool, note}]`.

### 6.5 Checks

Each kind gets a `check<Kind>(d)` as `checkFlow` does (`flow.pg:18`): the reason a description
cannot be drawn, or none. It names the part (`links[2]: right range 8..9 is past line 7`). The
numbers check (`numberFlags`) reads the new kinds' texts too, so an article's figure can't state
a number its chapter doesn't.

---

## 7. Open questions (only the ones that change what gets built)

1. **Q1. Docs read-only in the Writer?** The design only previews docs and runs their figure
   scripts. Editing them in the Writer would add the editor, the autosave, the live copy and the
   history to repo files that Claude sessions also write. Read-only, as designed, or editable?
2. **Q2. The new kinds for articles too?** The design lists them in Claude's menu
   (`prompts/visual.md`), so `article visual` can propose them. That adds their check-and-redraw
   path to the console's figure proposals. Both, or plans first?
3. **Q3. An article from a plan not built yet:** made with a warning (as designed), or refused
   until its commits are found?
4. **Q4. The phase 3 plan's figures:** redraw them with the new kinds as part of this work (they
   are the test bed named in 6.2), or leave that plan as it is and use the kinds from the next
   plan on?
5. **Q5. Which docs:** `/docs/superpowers/plans` and `specs` only (as designed), or every `.md`
   under `/docs` (`/docs/compiler/COMPILER_OVERVIEW.md` and the others)?

## 8. Rough size

| Part | Where | Size |
|---|---|---|
| 1. Doc preview | AstroTest: route, `docpreview.js`, `doc.astro`, tests | ~200 lines JS |
| | Tool: `docs.pg` (`docs`, `doc-figures`), tests | ~200 lines PgScript |
| | App: Docs tab, `DocEntry`, URL | ~300 lines C++ |
| 2. Article from a plan | A: `idea --from`, commits, sources, tests | ~200 lines PgScript |
| | B: `--describe`, `{{docFigures}}`, candidate 1 from a plan figure, tests | ~200 lines PgScript |
| 3. Richer figures | `kinds.pg` dispatch, `docfig.pg`, `svgEmbed`, `monoWidth`, CSS (two places), flow fix | ~250 lines PgScript + CSS |
| | `layout` / `mapping` / `code` / `decision` / `pair`, each with its check and tests | ~350 / ~300 / ~220 / ~250 / ~120 lines PgScript |
| | `sequence` (second wave) | ~250 lines PgScript |

Order: part 3's shared pieces and the flow fix first (the two plans' `figures.pg` move to
`docfig.pg`), then part 1 (the preview shows the new kinds as they land), then the kinds one by
one, then part 2.
