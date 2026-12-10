# Playground Tabs and Cheat Sheet Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The playground's panel under the canvas becomes three tabs (Log, Bytecode, Cheat sheet), the cheat sheet
lists the real engine calls a visitor needs (screen, time, mouse, keys, drawing, systems, print), every entry is run
by a test, and a third sample shows them in use.

**Architecture:** The cheat sheet is one PgScript file, `/examples/Columba/playground/cheatsheet.pg`, split into
entries by a marker line. A t1 test runs each entry as its own program. The page fetches the same file, parses it
with a pure function, and renders it in the Cheat sheet tab. The web build already copies the whole playground
folder, so no build change is needed.

**Tech Stack:** PgScript samples, C++17 gtest (`t1` in `/release`), plain JS ES modules with `node --test`,
playwright-core for `/examples/Columba/playground/check.mjs`, Astro site (AstroTest).

**Spec:** `/docs/superpowers/specs/2026-12-10-playground-tabs-and-cheatsheet-design.md`

## Global Constraints

- Every cheat sheet name is a real engine name: nothing playground-only. Code from the playground runs unchanged in
  `columba`.
- No AST or SSA tab.
- The page keeps working as today: one log render a frame, the hung-frame handling, the Firefox note, the code kept
  in the browser.
- Code comments ASCII only (no em dashes, no arrows, no multiplication sign). Visible page text plain, simple
  English, no em dashes. Sample and cheat sheet comments read by people new to PgScript: short, second person.
- No Python. No `Co-Authored-By` line. Stage files by name (other sessions share the trees), never `git stash`.
- Builds `-j4` at most, never a bare `-j`. AstroTest: commit, never push.

## Review Focus

1. **The clipboard API is refused** (no permission, or an older browser): Copy must still let the visitor take the
   example. Fallback: select the example's text and say "Press Ctrl+C to copy". Test: Task 2,
   `copy falls back to selecting the text` in check.mjs (stub `navigator.clipboard.writeText` to reject).
2. **The cheat sheet file fails to load** (404, offline): the tab says "The cheat sheet could not be loaded." and the
   rest of the page works. Test: Task 2, `parseCheatSheet` unit test for empty text, plus a check.mjs case serving
   a 404 for `cheatsheet.pg`.
3. **An error arrives while the Bytecode or Cheat sheet tab is open**: the Log tab shows a marker, cleared when the
   Log tab is shown. Test: Task 2, check.mjs `the log tab marks new errors`.
4. **Tabs switched while the program prints**: the log keeps every line and its scroll position (it is rendered
   while hidden, not rebuilt on show). Test: Task 2, check.mjs `the log keeps its lines across tab switches`.
5. **"Fits your screen" on a phone-width canvas**: the square is centred whatever the canvas size. Test: Task 2,
   check.mjs `fits sample centres its square` at 1280x800 and 390x844 (the pixel at the canvas centre is the
   square's colour).

---

### Task 1: The cheat sheet file, its test, and the "Fits your screen" sample

**Files:**
- Create: `/examples/Columba/playground/cheatsheet.pg`
- Create: `/examples/Columba/playground/samples/fits.pg`
- Modify: `/test/playground.cc` (the samples test lists `fits.pg`; a new cheat sheet test)

**Interfaces:**
- Produces: the cheat sheet format, which Task 2's parser reads:
  - A line `//// <Group> | <Title>` opens an entry. Lines before the first marker are the file's header (not an
    entry).
  - The entry's next lines that start with `// ` are its description (shown as text, `// ` removed), up to the first
    line that does not.
  - The rest, up to the next marker, is the example (trailing blank lines dropped). It is a whole program: its own
    `import` lines, and a system around anything that needs to run each frame.
  - Groups, in this order: `Screen`, `Time`, `Mouse and keys`, `Drawing`, `Systems`, `Output`. At least these
    entries: `Screen | Canvas size` (`size()` from `window`), `Time | Clock` (`clockMs()`), `Time | Frame time`
    (`deltaTime` in `onDelta`), `Mouse and keys | Mouse position` (`mousePosition()` from `input`, fields x and y),
    `Mouse and keys | Mouse button` (`isMouseDown(MOUSE_LEFT)`), `Mouse and keys | Key held` (`isKeyPressed(KEY_SPACE)`),
    `Drawing | A square` (`createEntity`, `Position`, `Viewport`, `Simple2DObject`), `Systems | A system`
    (`createSystem`, `onInit`, `onDelta`), `Output | Print` (`print`).
- Produces: `samples/fits.pg`, a square of a fixed size kept at the canvas centre (read `size()` every frame in
  `onDelta`), swaying with `clockMs()`, and following the mouse while the left button is down. Its colour is
  `[230, 120, 60]` (Task 2's check reads the centre pixel). One `print` at start.

- [ ] **Step 1: Write the failing tests** in `/test/playground.cc`:

```cpp
TEST(playground_test, each_cheat_sheet_entry_runs)
{
    // Split cheatsheet.pg on lines starting with "//// "; expect at least 9 entries, each with a non-empty
    // group, title and example. Run each example as its own main.pg in a fresh ECS (as each_sample_compiles_and_runs
    // does, with an input handler so mousePosition/isMouseDown/isKeyPressed work), step a few frames;
    // no script error reaches a sink. On failure, name the entry's group and title.
}

TEST(playground_test, the_cheat_sheet_has_the_six_groups_in_order)
{
    // The groups of the entries, first appearance order, are
    // {"Screen", "Time", "Mouse and keys", "Drawing", "Systems", "Output"}
}
```

  Add `fits.pg` to the files `each_sample_compiles_and_runs` runs.

- [ ] **Step 2: Run them, expect FAIL** (file missing)

Run: `make -C /home/corse/Documents/PgEngine/release t1 -j4 && cd /home/corse/Documents/PgEngine/release && ./t1 --gtest_filter='playground_test*'`

- [ ] **Step 3: Write `cheatsheet.pg` and `samples/fits.pg`.** Check each call's real behaviour in
  `/src/Engine/Systems/windowmodule.h` and `/src/Engine/Helpers/inputmodule_vm.h` before writing its description.

- [ ] **Step 4: Run them and the full t1, expect PASS**

Run: `cd /home/corse/Documents/PgEngine/release && ./t1 --gtest_filter='playground_test*' && ./t1`

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/playground/cheatsheet.pg examples/Columba/playground/samples/fits.pg test/playground.cc
git commit -m "playground: a cheat sheet of real engine calls, each entry run by a test, and the fits-your-screen sample"
```

### Task 2: The tabs, the cheat sheet tab, and the third sample in the page

**Files:**
- Modify: `/examples/Columba/playground/playground.js`, `/examples/Columba/playground/playground.css`
- Modify: `/examples/Columba/playground/playground.test.mjs`, `/examples/Columba/playground/check.mjs`
- Copy into AstroTest: `/home/corse/Documents/AstroTest/public/playground/` (README step)

**Interfaces:**
- Consumes: the cheat sheet format and `samples/fits.pg` (Task 1).
- Produces, exported from `playground.js`:
  - `export function parseCheatSheet(text)` returning `[{group, title, description, example}]` in file order
    (`description` joined with `\n`, `example` without trailing blank lines). Text with no marker gives `[]`.
  - `SAMPLES` gains `{ id: 'fits', name: 'Fits your screen', file: 'samples/fits.pg' }` (third).

The panel under the canvas becomes an ARIA tab list: `Log` (selected at start), `Bytecode`, `Cheat sheet`; arrow
keys move between tabs. The bytecode `<details>` goes away; its text is the Bytecode tab's content (same
"set only when it changed" rule). Each panel keeps its own scroll. The log is still rendered while its tab is
hidden. While another tab is shown, a new `error` or `stopped` entry puts a marker on the Log tab's label
(a dot, with an accessible name "new errors"); showing the Log tab clears it.

The Cheat sheet tab fetches `{base}cheatsheet.pg` once (on first show), and renders groups as headings, each entry
as its title, its description, the example in a `<pre>`, and a Copy button. Copy uses
`navigator.clipboard.writeText`; when it rejects or is missing, select the `<pre>`'s text and show
"Press Ctrl+C to copy" next to the button. "Copied" shows for 2 s on success. A failed fetch shows
"The cheat sheet could not be loaded." Render with `textContent` only.

- [ ] **Step 1: Write the failing tests** in `playground.test.mjs`:
  - `parseCheatSheet` on a two-entry text gives two entries with the right group, title, description and example,
    and the header lines before the first marker are not an entry
  - `parseCheatSheet('')` and text without a marker give `[]`
  - an entry with no description line gives `description` `''`
  - `SAMPLES` has three entries, the third `fits`

- [ ] **Step 2: Run, expect FAIL**

Run: `node --test /home/corse/Documents/PgEngine/examples/Columba/playground/*.test.mjs`

- [ ] **Step 3: Implement** the parser, the tabs, the cheat sheet tab, the Log marker, the third sample, and the
  styles (the page's existing tokens and the site's theme rules).

- [ ] **Step 4: Run, expect PASS**

Run: `node --test /home/corse/Documents/PgEngine/examples/Columba/playground/*.test.mjs`

- [ ] **Step 5: Update `check.mjs`**: the bytecode check now opens the Bytecode tab; add the Review Focus checks
  `copy falls back to selecting the text`, `the cheat sheet could not be loaded` (the check's server answers 404 for
  `cheatsheet.pg` in that case), `the log tab marks new errors`, `the log keeps its lines across tab switches`,
  `fits sample centres its square` (1280x800 and 390x844), and `every cheat sheet entry has a Copy button`.

- [ ] **Step 6: Build and check, 3 runs**

Run: `make -C /home/corse/Documents/PgEngine/em-nothreads ColumbaPlaygroundWeb -j4`, then from the scratchpad
(playwright-core installed there): `node /home/corse/Documents/PgEngine/examples/Columba/playground/check.mjs /home/corse/Documents/PgEngine/em-nothreads/playground-web`
Expected: every line `ok` in each of 3 runs.

- [ ] **Step 7: Commit (PgEngine)**

```bash
git add examples/Columba/playground/playground.js examples/Columba/playground/playground.css examples/Columba/playground/playground.test.mjs examples/Columba/playground/check.mjs
git commit -m "playground: log, bytecode and cheat sheet tabs, and the fits-your-screen sample in the picker"
```

- [ ] **Step 8: Site.** Copy as `/examples/Columba/playground/README.md` says, `npm run build` in AstroTest, serve
  `dist` with CORS (`npx http-server dist -p 8081 --cors -c-1`), open `/playground/` at 1280x800 and 390x844 with
  playwright, look at the screenshots (tabs, cheat sheet, fits sample). Commit in AstroTest (`playground: tabs and
  a cheat sheet`), stage by name (leave the writer/ changes), do not push.
