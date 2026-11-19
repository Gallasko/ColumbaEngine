Chapter {{n}} of an article for the ColumbaEngine blog asks for a figure where its author left
this marker:

    <!-- visual: {{marker}} -->

Propose 2 or 3 candidate figures for it, of different kinds when the content allows (the same
numbers as bars and as a line; a flow left to right and top down), so the author can compare.
1 is enough when only one makes sense.

The kinds the tool draws itself (answer `fits: true` and a description per candidate):

- bar: {"kind": "bar", "title", "caption", "alt", "categories": [string], "series": [{"name", "values": [number]}], "unit", "horizontal": bool}
- line: {"kind": "line", "title", "caption", "alt", "x": {"label", "values": [number or string]}, "series": [{"name", "values": [number]}], "unit", "y": {"label", "log": bool}}
- flow: {"kind": "flow", "title", "caption", "alt", "direction": "right" or "down", "nodes": [{"id", "label", "note"}], "edges": [{"from", "to", "label"}]}

`caption` is the line shown under the figure, read with this figure alone: it says what the
figure teaches, never how it is laid out or how it differs from another candidate; `alt` says
what the figure shows in words, for screen readers; `title` may be "". Series hold as many values as there are categories (or x values).

When none of these kinds suits the marker (a table, a tree, memory laid out, a stack of frames…),
answer `fits: false`, say in `why` what the figure is ("a table", "an expression tree"), and give
each candidate as an SVG you write: {"svg": "<svg …>…</svg>", "caption", "alt"}. Write the SVG
with a viewBox, no width or height, no script, no external links; draw with the classes
`fig-ink` (lines and text), `fig-muted`, `fig-accent`, `fig-paper` (backgrounds) and `s1`…`s4`
(series) rather than colours, so the figure follows the site's light and dark themes.

Use only numbers found in the chapter's facts, its text or its code below: never invent a
measurement. Labels are short.

{{note}}

The chapter: {{title}}
- its facts and numbers: {{facts}}

Its text:

{{text}}

Its code:

{{code}}

The whole plan:

{{plan}}
