# Writer: the visual maker — design

Agreed with the author 2026-11-17 (approval of this document pending). Project 4 of the writing
tool. Builds on the `article` tool (`/tools/writer/`), the Writer app (`/examples/Writer/`) and the
site's dev-only preview (AstroTest `src/preview/`, `src/lib/writer/preview.js`).

## Why

Chapters ask for figures: the plan has a `visual:` line per chapter and drafts leave
`<!-- visual: what it shows -->` where one belongs. Nothing makes them: the preview shows an amber
note and no published post has a single figure. The author wants the figures **drawn in PgScript**,
so this work also tests and upgrades the engine, with two fallbacks when the drawing is not good
enough (an SVG written by Claude, or an image file), and **several designs** to choose from when
the content allows it, to get a sense of another kind of figure.

## Goals

- For each visual marker of a chapter, **candidates**: Claude describes 2–3 figures (different
  kinds when the content allows: bars or a line; a flow left to right or top down), the tool
  draws each as SVG in PgScript. The author **picks** one, or asks **again** with a note.
- **Kinds drawn in PgScript** (first): **bar charts** (one or several series), **line charts**
  (one or several series), **flow diagrams** (boxes and arrows).
- **When no kind fits** (the author's answer: most real markers are tables, trees, stacks of
  frames, byte cells…): the same round gives **Claude-written SVG candidates** instead, so no
  call is wasted. PgScript kinds are added later, one at a time, as the misses show which are
  worth it (each round records which markers no kind fitted, and why).
- **Fallbacks:** "Claude's SVG" (Claude writes the SVG itself; the tool checks and themes it) and
  "Use a file" (an SVG or a PNG/JPEG/WebP the author gives). Both become candidates like the others.
- **Numbers from the facts:** every number in a chart's data must appear in the chapter's `facts:`
  line, its text or its code file; a candidate with a number found nowhere is drawn but flagged
  ("numbers not in the chapter: 412") in the preview and in the Writer.
- **The site's look:** figures inline in the article (`<figure>` with an `<svg>` and a
  `<figcaption>`), colours and fonts from the site's CSS, so they follow light and dark.
- **Where the author works:** the Writer runs everything (a Figures card for the marker the cursor
  is in); the preview shows the candidates side by side at the marker, numbered as the Writer's
  buttons, and the chosen figure as it will be published.
- **Edit by hand:** each candidate's description is a JSON file the author can edit in the Writer;
  saving it draws it again.
- **Stitch** writes the chosen figure in place of its marker.
- **History:** every round, pick, fallback and redraw is an event of the article's history.

## Non-goals

- The mind map of the records (third Writer screen): its own design later.
- Figures drawn inside the Writer (needs text in the engine's SVG path; nanosvg drops `<text>`):
  a later engine project.
- Pixel images made by Claude (it cannot); other kinds (layout rows, tables, trees) until asked:
  Claude's SVG covers them meanwhile.
- Interactive or animated figures.

## Approaches

1. **Commands, the Writer's buttons, the preview to look at** (chosen): fits the existing split
   (the Writer runs every command, the preview only shows), testable with the fake Claude.
2. Pick in the browser through a dev-only endpoint running the tool: one place to look and click,
   but a second way to run commands and the site's dev server running tools.
3. 1 plus figures drawn in the Writer: needs text in the engine's SVG rendering first; later.

## Figures on disk

`writer/articles/<slug>/visuals/<id>/`, `<id>` = `NN-k` (chapter NN, its k-th visual marker when
first made). In it:
- `figure.json`: `{id, chapter, marker, round, candidates: [{n, kind, source, flags}], chosen}`;
  `marker` is the marker's text (what it shows), `source` is `pgscript`, `claude` or `file`,
  `chosen` the candidate number or null.
- per candidate n: `n.json` (the description, for `pgscript`), `n.svg` (the drawing), or
  `n.<ext>` for a raster file.

A marker is matched to its figure **by its text**: changing a marker's text unlinks it (the Writer
says "no figure for this marker yet"); moving it keeps it. *(My call.)* Figures are made only from
the markers of the chapter's own file `chapters/NN.md` (picked, or the author's own in progress):
each voice words its markers differently, so a figure made on a draft would be lost at the pick.
In a draft the markers stay notes, in the preview and in the Writer (no Figures card there).

## Descriptions (Claude's answer, the JSON files)

The answer of a round: `{fits, why, candidates}`: `fits` false when none of the kinds suits the
marker (`why` says what it is: "a table", "an expression tree"), and then `candidates` are SVGs
written by Claude (`{svg, caption, alt}`, checked as `visual-claude`'s); else descriptions.

Common: `{kind, title, caption, alt}` (`alt`: the figure in words for screen readers), plus:
- `bar`: `{categories: [string], series: [{name, values: [number]}], unit, horizontal}`.
- `line`: `{x: {label, values: [number or string]}, series: [{name, values: [number]}], unit,
  y: {label, log}}`.
- `flow`: `{direction: "right" | "down", nodes: [{id, label, note}], edges: [{from, to, label}]}`.

The tool refuses a description that does not fit its kind (missing keys, series lengths unequal,
an edge to an unknown node) and says why; Claude is asked for 2–3 per marker, 1 is enough.

## The tool (`/tools/writer/`)

- `lib/svg.pg` (elements, attributes, text escaping), `lib/charts.pg` (bar and line: scale from
  the data, round tick values, axes, labels, legend for several series), `lib/flow.pg` (layered
  layout: nodes in columns by their distance from the first, box sizes from an estimate of the
  label's width, arrows between box edges, edge labels).
- Every SVG: a `viewBox` and no fixed pixel size (it scales to the column), `role="img"` and the
  `alt` as `<title>`, classes only (`fig-axis`, `fig-bar s1`, `fig-line s2`, `fig-node`…), no
  colours or fonts of its own: the site's CSS gives them.
- Commands:
  - `article visual <slug> <n> [--again "note"] [--marker "<text>"]`: a round of candidates for
    each marker of chapter n without a chosen figure (or the one named); `--again` replaces the
    candidates of that marker with a new round, the note in the prompt.
  - `article visual-pick <slug> <id> <n>`.
  - *(My call.)* A marker is named by its id once it has one, or by `<n> --marker "<text>"`;
    whichever command first touches a marker (`visual`, `visual-claude`, `visual-file`) makes
    its folder and id, so the fallbacks work on a marker that never had a round.
  - `article visual-claude <slug> <id> ["note"]`: Claude writes an SVG (schema `{svg, caption,
    alt}`); the tool keeps it only if it is one `<svg>` element and removes `<script>`,
    `<foreignObject>`, `on*` attributes and any `href` that is not `#…`; it replaces fixed
    colours with the site's classes where it can (fill/stroke on shapes) and leaves the rest.
  - `article visual-file <slug> <id> <path>`: an `.svg` (cleaned as above) or `.png`, `.jpg`,
    `.jpeg`, `.webp`, copied in.
  - `article visual-draw <slug> <id>`: draws the `pgscript` candidates again from their JSON
    (after a hand edit); a description that no longer fits says why and keeps the old drawing.
  - `state --json`: each chapter gains `figures: [{id, marker, chosen, candidates: [{n, kind,
    source, flags}]}]`, and a visual marker with a chosen figure no longer counts in `markers`.
- Prompt `prompts/visual.md`: the plan, the chapter text, its facts and code, the marker, the
  kinds and their JSON shapes, "only numbers from the facts, the text or the code", "2–3
  candidates of different kinds when the content allows", the note on `--again`.
- `stitch`: each marker with a chosen figure becomes `<figure class="article-figure">` + the SVG
  (or `<img src="/blog/<slug>/<id>.<ext>" alt="…">`, the file copied to the site's
  `public/blog/<slug>/`) + `<figcaption>`; a marker without one stays and stitch's findings say
  so.
- History events: `visual` (the round: prompt, model, `fits` and `why`, descriptions, refused ones
  and why),
  `visual-pick`, `visual-claude`, `visual-file`, `visual-draw`.
- **The engine is upgraded, not worked around:** what PgScript lacks for this (it prints floats
  as `2.500000`, has no `log10`, no sort) is added to the engine as natives with their tests and
  listed in the final report; the drawing itself stays PgScript.

## The site (AstroTest, `main`, not deployed)

- The preview: at a visual marker, the chosen figure as it will be published; with candidates and
  no choice, the candidates side by side (wrapping), each headed by its number (the Writer's
  buttons), its kind and its flags; with none, the amber note as today.
- `prose.css` gets the figure styles (`.article-figure` and the SVG classes), colours from the
  site's variables for light and dark, a palette of 4 series colours.
- Node tests for the preview's figures.

## The app (`/examples/Writer/`)

- A **Figures** card in the right column when the editor's cursor is on a line holding a visual
  marker: the marker's text, its candidates (number, kind, flags, chosen), and **Make** (or
  **Again** with the console input as the note), **Pick 1/2/3…**, **Claude's SVG**, **Use a file**
  (a path field). A proposal pending takes the place first; the card comes back after.
- The files panel lists a chapter's figures' JSON descriptions under it (editable); saving one
  runs `visual-draw`.
- The preview reloads by itself as files change (the visuals folder is under `writer/articles/`).

## Left to the builder

- The look of the charts (sizes, spacing, tick count) and of the flow layout, within the classes.
- The width estimate for labels (a per-character table is enough).
- The fake replies for the tests (`visual.json` with three candidates, one refused shape, one with
  a number not in the facts; `visual-claude.json` with a `<script>` to remove).
