# Playground: Log and Bytecode tabs, and a cheat sheet

Date: 2026-12-10
Branch: `dev`. Builds on the [script playground](2026-12-10-script-playground-design.md), which is built.

## Why

Two requests from the author:

- **Tabs.** The panel under the canvas holds the log, with the bytecode in a closed section under it. The author wants
  tabs instead. An AST tab and an SSA tab were asked for, then dropped: the AST has no readable printer, and the
  SSA belongs to the O3 analysis while the playground runs at O0.
- **Values that follow the viewer, without a toy API.** Like Shadertoy's `iResolution` and `iTime`, but the author's
  call is to *not* add playground-only globals: code written in the playground must run unchanged in `columba` or
  an export once downloaded. The values already exist (`size()`, `clockMs()`, `deltaTime`, `mousePosition()`...).
  What is missing is finding them. A cheat sheet does that.

## Goals

1. **Tabs under the canvas: Log (default), Bytecode, Cheat sheet.** One visible at a time. The bytecode leaves its
   closed `<details>` section for its tab. The Log tab says when it has new error lines while another tab is open
   (a marker on its label, cleared when the Log tab is shown).
2. **Cheat sheet tab.** Short entries, grouped: the screen (`size()`), time (`clockMs()`, `deltaTime` in `onDelta`),
   the mouse and keys (`mousePosition()`, `isMouseDown(MOUSE_LEFT)`, `isKeyPressed(KEY_SPACE)`), drawing a square
   (`createEntity`, `Position`, `Viewport`, `Simple2DObject`), systems (`createSystem`, `onInit`, `onDelta`), and
   `print`. Each entry shows the import it needs, the call, and a short example, with a Copy button that copies the
   example. Every name is a real engine name: nothing playground-only.
3. **The cheat sheet is tested.** Its entries live in one `.pg` file under `/examples/Columba/playground/`, written so
   the page can split it into entries (a comment line opens each entry with its group and title). Each entry is a
   whole small program with its own imports. A t1 test runs every entry in an ECS for a few frames and expects no
   script error, so an entry cannot go stale when the engine changes.
4. **A third sample, "Fits your screen".** A square kept at the centre with `size()` (so a resize or a phone
   still centres it), moving with `clockMs()`, and following the mouse while the button is down. It uses only
   cheat sheet entries.

## Non-goals

- AST and SSA tabs (dropped by the author).
- Playground-only globals such as `iTime` (turned down by the author: the code must run outside the playground).
- A download button (not asked; the code is already plain Columba code).

## Anti-goals

- A cheat sheet entry that does not run, or names something that exists only in the playground.
- A tab change that loses the log or the scroll position of a tab.

## Approaches

- **Cheat sheet placement:** a tab beside Log and Bytecode (chosen by the author) over a panel sliding over the
  editor (covers the code, a new phone layout).
- **Cheat sheet source:** one `.pg` file run by a test (chosen by the author) over hand-written HTML (quicker, but
  nothing catches a wrong entry).

## Constraints

- Same as the playground: O0, no-threads build, ASCII comments, no Python, no Co-Authored-By line, builds with `-j4`
  at most when the agent builds.
- The page keeps working as today: the log's batching (one render a frame), the hung-frame handling, the Firefox
  note, the code kept in the browser.

## Left to the builder

- The cheat sheet file's exact entry marker and how the page parses it.
- How the tabs look (the page's existing styles and the site's theme tokens), keyboard use (arrow keys between
  tabs, as an ARIA tab list), and the phone layout.
