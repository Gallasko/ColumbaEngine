# Playground: Log, Bytecode and SSA tabs, and a cheat sheet

Date: 2026-12-10
Branch: `dev`. Builds on the [script playground](2026-12-10-script-playground-design.md), which is built.

## Why

Two requests from the author:

- **Tabs.** The panel under the canvas holds the log, with the bytecode in a closed section under it. The author wants
  tabs: Log, Bytecode and SSA, so a curious visitor can see what the compiler makes of their script. AST was asked
  for, then dropped (the AST has no readable printer).
- **Values that follow the viewer, without a toy API.** Like Shadertoy's `iResolution` and `iTime`, but the author's
  call is to *not* add playground-only globals: code written in the playground must run unchanged in `columba` or
  an export once downloaded. The values already exist (`size()`, `clockMs()`, `deltaTime`, `mousePosition()`...).
  What is missing is finding them. A cheat sheet does that.

## Goals

1. **Tabs under the canvas: Log (default), Bytecode, SSA, Cheat sheet.** One visible at a time. The Log tab says
   when it has new error lines while another tab is open (a dot or a count on its label).
2. **SSA tab.** The SSA of the visitor's `main.pg`, as `PgCompilerBootstrap --dump-ssa` prints it today: each
   top-level statement, function and method, the inferred types, and what the analysis proves. It is computed for
   display only. The program still runs at O0.
3. **One SSA printer.** The `--dump-ssa` code moves out of `/examples/PgCompiler/application.cpp` (`dumpSsa`) into
   the engine library, returning text. The CLI prints that text, unchanged. The playground runner sends it as
   `@pg:ssa <line>` lines, after the bytecode and before `@pg:run`.
4. **Cheat sheet tab.** Short entries, grouped: the screen (`size()`), time (`clockMs()`, `deltaTime` in `onDelta`),
   the mouse and keys (`mousePosition()`, `isMouseDown(MOUSE_LEFT)`, `isKeyPressed(KEY_SPACE)`), drawing a square
   (`createEntity`, `Position`, `Viewport`, `Simple2DObject`), systems (`createSystem`, `onInit`, `onDelta`), and
   `print`. Each entry shows the import it needs, the call, and a one-line example, with a Copy button that copies
   the example. Every name is a real engine name: nothing playground-only.
5. **The cheat sheet is tested.** Its entries live in one `.pg` file under `/examples/Columba/playground/`, written so
   the page can split it into entries (a comment line opens each entry with its group and title). A t1 test compiles
   every entry, so an entry cannot go stale when the engine changes.
6. **A third sample, "Fits your screen".** A square kept at the centre with `size()` (so a resize or a phone
   still centres it), moving with `clockMs()`, and following the mouse while the button is down. It uses only
   cheat sheet entries.

## Non-goals

- An AST tab (dropped by the author).
- Playground-only globals such as `iTime` (turned down by the author: the code must run outside the playground).
- Changing the engine's SSA dump format. The text moves, it does not change.
- A download button (not asked; the code is already plain Columba code).

## Anti-goals

- A cheat sheet entry that does not compile, or names something that exists only in the playground.
- The SSA work slowing Run down noticeably. If the analysis adds more than about 200 ms on the samples, it is
  computed only when the SSA tab is open (the run message tells the frame whether to make it).
- `PgCompilerBootstrap --dump-ssa` printing anything different from today.

## Approaches

- **SSA:** one sensible way: move `dumpSsa` into the engine and share it. Copying it into the playground was
  dropped (two copies drift).
- **Cheat sheet placement:** a fourth tab (chosen by the author) over a panel sliding over the editor (covers the
  code, a new phone layout).
- **Cheat sheet source:** one `.pg` file compiled by a test (chosen by the author) over hand-written HTML (quicker,
  but nothing catches a wrong entry).

## Constraints

- Same as the playground: O0, no-threads build, the engine seams stay off unless set, ASCII comments, no Python, no
  Co-Authored-By line, builds with `-j4` at most when the agent builds.
- The SSA analysis needs the parsed statements of `main.pg`. The listing already compiles `main.pg` once in its own
  VM (`bytecodeListing` in `/examples/Columba/playground.cpp`), and the SSA is made beside it.
- When the analysis refuses the program, the dump already says so ("the analysis refused the program: ..."). The
  tab shows that text as is.

## Left to the builder

- Where the moved printer lives (for example `/src/Engine/Compiler/ast/analysis/ssa_dump.h/.cpp`) and its exact
  signature (text out, from a VM and a file name or parsed statements).
- The cheat sheet file's exact entry marker and how the page parses it, and the test's shape (an entry may need a
  few lines around it to compile, such as an import or a system).
- How the tabs look (they follow the page's existing styles and the site's theme tokens), keyboard use (arrow keys
  between tabs), and the phone layout.
- Measuring the SSA cost, and gating it on the open tab only if the anti-goal's budget is passed.
