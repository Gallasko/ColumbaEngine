An SVG you write has a viewBox and no width or height, no script, no external link or image.
It takes its colours from the site's classes, never from colours of its own, so it follows the
site's light and dark themes:
- Fills (text, solid shapes): `fig-ink`, `fig-muted`, `fig-accent`, `fig-paper` (the page's
  background), `s1`…`s4` (series).
- A class's fill wins over a `fill="none"` attribute: a shape meant to be hollow never has a fill
  class.
- An outlined box: `fig-node` (the card's fill, an accent outline); or `fig-paper fig-ink-line`
  (the background's fill, an ink outline).
- Lines and arrows: a `<line>` or `<polyline>` with `fig-ink`, `fig-muted` or `fig-accent` is drawn
  in that colour; any other hollow stroke (a `<path>`, a `<rect>` outline alone) is `fig-edge`
  (muted), `fig-ink-line` with `style="fill:none"` (ink), or `fig-line s1`…`s4` (a series colour);
  an arrowhead is `fig-arrowhead`.
