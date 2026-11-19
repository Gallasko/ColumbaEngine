# Writer: Claude fixes a figure from the console — short design

Agreed with the author 2026-11-17 ("source and picture"). Builds on the console
(`2026-11-17-writer-console-and-history-design.md`) and the visuals
(`2026-11-17-writer-visuals-design.md`).

**Why:** a chosen figure sometimes has a flaw (labels overlap, a value cut); the author wants the
Claude of the console to see it and fix it.

**What:**
- The Writer passes `--figure <id>` to `article ask` when the editor's cursor is on a visual marker
  that has a figure; the line above the request says "About figure NN-k".
- The tool renders the figure as a PNG with headless Chrome (`config.chrome`, default
  `google-chrome`) and the site's CSS (`src/styles/global.css`, `prose.css`), in
  `visuals/<id>/render/<n>.png`; no Chrome: the prompt says there is no picture.
- The prompt holds the figure's marker, the chosen candidate (every candidate while none is chosen):
  its description (`n.json`) or its SVG (`n.svg`), and the picture's path, which Claude may Read
  (its folder added to Claude's dirs).
- Those files are changeable by the proposal. `apply` checks them before writing anything: a
  description must still parse and fit its kind, an SVG goes through the cleaner; then a changed
  description is drawn again (its flags too).

**Not:** raster files (a PNG or JPEG candidate) are shown but not changeable; a figure in a draft.

**Approaches:** source only (cheaper, overlaps hard to see from coordinates) vs source and picture
(chosen).
