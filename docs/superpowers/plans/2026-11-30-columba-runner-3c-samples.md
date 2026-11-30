# Columba Runner, Phase 3c (the three samples) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Three sample programs ship with `columba` (boids, tiles, atlas), written only in PgScript. They drive the API.

**Architecture:**
- Each sample is a folder under `/examples/Columba/samples/` with a `main.pg`, its scripts, and no assets that are not ours.
- The atlas tool needs three engine additions, each reachable from every VM or the program:
  - the program's command-line arguments (`args` in `main.pg`);
  - an image's size (`imageSize`);
  - a grid atlas loaded from script (`loadGridAtlas`).
- Boids and tiles use only what exists.

**Tech Stack:** PgScript, C++17 for the three engine additions, googletest (`t1`), headless runs with screenshots (`xwd` plus the scratchpad `xwd2png.py`) for the samples.

**Spec:** `/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md`, section 5 ("Samples"). Phase 3b (hot reload) is parked, see `/examples/Columba/TODO.md`.

**Calls (mine, check them):**
- **Program arguments.** Everything after the script on the command line goes to the program, options included, as `love . args` does: `columba main.pg atlas.png 16 16`. `main.pg` sees them as the global `args`, a list of strings. Hooks don't see it; `main.pg` passes what systems need through `sysData` or components. Today a second word is an error ("one script only"); that test changes.
- **The atlas tool has no file dialog.** The image comes as an argument. Without one, the window shows how to run it. The tool ships no image: the repo's art in `res/ext` is third-party.
- **Tiles are drawn as coloured squares,** with no tileset image. They are named `grass`, `water`, `sand`, `stone` and `empty`.
- **Tiles paints while the left button is held.** The palette sits right of the grid, so a click on a button never paints.
- **The map is saved as one string** in `sysData`, one character per cell, through the save phase 2 built. `E` writes `map.json` next to `main.pg`.
- **Boids reads and writes positions through the component proxies,** as any program does. The grid (spatial hash) is in the script. The sample's default count is the count measured at 60 fps on this machine; the plan doesn't force 2,000. A gap is reported as an optimizer target, with the profile, not fixed in C++.

## Global Constraints

- Work on `Chronicle` in `/home/corse/Documents/PgEngine`. Parallel sessions share the tree: no stash, no whole-file rewrites of shared files. Commit only the task's files (`git commit -- <paths>`, `git add` new files first). Check `git diff CMakeLists.txt` holds only your line before committing it.
- Builds: `cd /release && make -j4 <target>`.
- `t1`, `test_compiler` and `test_chronicle` keep passing.
- No SDL or GL call from an ECS worker. A hook that loads a texture is queued (phase 1).
- "If a sample needs a C++ line, the runner is not done" (spec): no sample-specific C++.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- **`columba main.pg` run with an argument that looks like an option** (`main.pg --width 3`): it goes to the program, not the runner. Test in Task 1 (`words_after_the_script_are_the_programs`).
- **`imageSize` of a missing or broken file, `loadGridAtlas` with a tile bigger than the image or of 0:** a runtime error naming the file, never a crash or an empty atlas drawn as garbage. Tests in Task 1.
- **Tiles: a click at the grid's last pixel or just outside it.** The cell is computed with floor and bounds-checked; nothing is painted outside. Verified by the Task 3 run (paint at the four corners, screenshot).
- **Tiles: the save on the second run.** The map painted in the first run comes back on the second, and `map.json` holds the same map. Verified in Task 3 (two runs, screenshots, `cat map.json`).
- **Boids at the window edge, and two boids at the same place:** they wrap around, and there's no division by zero when a neighbour is at distance 0. Verified in Task 2 (spawn a flock at one point; no NaN positions: the run prints none).

---

## File Structure

| File | Responsibility |
|---|---|
| Modify `/examples/Columba/runneroptions.h/.cpp`, `/test/runneroptions.cc` | `RunnerOptions::programArgs` |
| Modify `/examples/Columba/application.cpp` | Defines `args` in the program VM |
| Modify `/src/Engine/Renderer/renderernativemodule.h`, `/src/Engine/Renderer/renderer.h` | `imageSize`, `loadGridAtlas`; `queueRegisterGridAtlas` |
| Create `/test/rendermodule.cc` (in t1) | Tests of `imageSize` and `loadGridAtlas` |
| Create `/examples/Columba/samples/boids/main.pg`, `flock.pg` | Boids |
| Create `/examples/Columba/samples/tiles/main.pg` | Tiles |
| Create `/examples/Columba/samples/atlas/main.pg` | Atlas |
| Modify `/examples/Columba/README.md`, `.gitignore` | Samples, `args`, the two renderer functions; ignore `samples/tiles/map.json` |

---

### Task 1: Program arguments, `imageSize`, `loadGridAtlas`

**Files:** see the table above (rows 1-4).

**Interfaces:**
- Produces:
  - **`RunnerOptions`:** `std::vector<std::string> programArgs;`. The first word that isn't a runner option is the script, and every word after it is an argument.
  - **`args` global:** `ColumbaApp` defines it in the program VM, before running `main.pg`, as a list of strings (`vm->createVector()` filled with `createString`).
  - **`imageSize(path)`** (renderer module) returns `{width, height}` from `stbi_info`.
    - It is a runtime error when the file can't be read: `imageSize: cannot read <path> as an image`.
  - **`loadGridAtlas(name, path, frameWidth, frameHeight)`** (renderer module) returns `{columns, rows, count}`.
    - It registers the atlas with a `GridAtlasLoader`; the frames are named `<name>.<i>`, row by row.
    - It goes through `MasterRenderer::queueRegisterGridAtlas(name, path, imageW, imageH, frameW, frameH)`, a new queue function like `queueRegisterAtlasTexture` that emplaces the grid loader's atlas. That is the same queueing rule as the phase 1 loads: at once during setup, by the next render pass while the ECS runs.
    - It is a runtime error when the image can't be read (as `imageSize`), when a frame size is not a positive int, or when a frame is larger than the image: `loadGridAtlas: a <w>x<h> frame does not fit in <W>x<H>`.
- [ ] **Step 1: Failing tests.**
  - `runner_options_test.words_after_the_script_are_the_programs`: `columba --width 800 main.pg atlas.png --width 3`. Expected: script `main.pg`, width 800, `programArgs == {"atlas.png", "--width", "3"}`.
  - The existing "one script only" test: replace it with `two_words_are_a_script_and_an_argument`.
  - `render_module_test.image_size_reads_a_png`: `imageSize("res/sprites/pistol.png")` gives 64×64 (run from `/release`; that png is copied there; if not, write a 3×2 png with `stbi_write_png` into a temp folder).
  - `render_module_test.a_missing_image_is_an_error`: `RUNTIME_ERROR`.
  - `render_module_test.a_grid_atlas_counts_its_frames`: `loadGridAtlas("g", <64x64 png>, 16, 32)` gives columns 4, rows 2, count 8.
  - `render_module_test.a_frame_larger_than_the_image_is_an_error`: 128×16 → `RUNTIME_ERROR`. 0×16 → `RUNTIME_ERROR`.

  The renderer tests use a `MasterRenderer` with no GL. The queued registration isn't run, so they check only the returned values.
- [ ] **Step 2: Run** `make -j4 t1 && ./t1 --gtest_filter='runner_options_test.*:render_module_test.*'`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`.
- [ ] **Step 5: Commit** "Columba: a program's arguments; PgScript: imageSize and loadGridAtlas".

---

### Task 2: The boids sample

**Files:** Create `/examples/Columba/samples/boids/main.pg`, `/examples/Columba/samples/boids/flock.pg`.

**Interfaces:**
- **`main.pg`:**
  - `setTitle("Boids")`;
  - a text at (10, 10) named in `sysData` by its entity id (`stats`);
  - a system `Flock` that owns `Boid` (`vx`, `vy` defaults 0) and runs `onInit("flock.pg")`'s spawn, `onDelta`, and `onEvent("OnMouseClick", ...)`, which adds 50 boids at the click;
  - `noSave()`: a flock is not saved.
- **`flock.pg`** (functions only, imported by the handlers):
  - `spawn(n, x, y, spread)`: an entity each with Position (6×6), Viewport, Simple2DObject (a colour from its heading) and Boid with a random velocity;
  - `step(dt)`, which:
    1. builds a grid of cells of `RADIUS = 40` from every boid's position (a table keyed `cx * 10000 + cy`, each a list of indexes);
    2. for each boid, reads the 3×3 cells around it;
    3. computes separation (neighbours closer than 16, weighted by 1/d, skipping d = 0), alignment and cohesion within `RADIUS`;
    4. clamps the speed to 60..160 px/s;
    5. moves the boid and wraps it at the window's `size()`;
    6. writes the position and velocity back through the proxies.
  - Weights: separation 1.6, alignment 1.0, cohesion 0.8. The colour is written only when the heading changes by more than 30°.
- **The stats text,** every 0.5 s: `<n> boids  <ms> ms/frame  <fps> fps`, from the mean `deltaTime`.
- **Start count:** 300. Then measure (Step 2) and set the default to the most that holds 60 fps.
- [ ] **Step 1: Run** `columba samples/boids/main.pg --quit-after 6` headless. Take a screenshot at 4 s: the boids flock (clusters, not noise). The log has no runtime error.
- [ ] **Step 2: Measure.**
  - Run at 300, 1000 and 2000 boids (a temporary `args`-free constant edit), reading the stats line from a screenshot or a `print` every 2 s.
  - Put the counts and ms/frame in the commit message.
  - If 2,000 can't hold 60 fps, profile one run (`perf record -g` on `columba`; top 10 symbols) and add the finding to `/examples/Columba/TODO.md` as an optimizer target. Set the sample's start count to the measured 60 fps count.
- [ ] **Step 3: Click check.** Not scriptable headless without XTest. The `OnMouseClick` handler is the same code path as `spawn`, which Step 1 ran. Verify the handler compiles by sending a `StandardEvent("OnMouseClick", "x", 400.0, "y", 300.0)` from a temporary `onInit` line, then remove that line.
- [ ] **Step 4: Commit** "Columba: the boids sample".

---

### Task 3: The tiles sample

**Files:** Create `/examples/Columba/samples/tiles/main.pg`; `/examples/Columba/.gitignore` adds `samples/tiles/map.json`.

**Interfaces:**
- **Layout:** a 20 × 14 grid of 32 px cells at (16, 16). Its right edge is x = 656; the palette is at x = 680.
- **Tiles:** a constant list of `{name, colour, char}`:

  | name | colour | char |
  |---|---|---|
  | `empty` | `[40, 40, 50]` | `.` |
  | `grass` | `[90, 170, 80]` | `g` |
  | `water` | `[60, 120, 210]` | `w` |
  | `sand` | `[220, 200, 130]` | `s` |
  | `stone` | `[130, 130, 140]` | `r` |

- **Palette:** `buildTree({kind: "Panel", x: 680, y: 16, width: 160, flow: "vertical", padding: 8, spacing: 6, children: [a Button per tile, name = tile name, its colour as r/g/b, text = name, scale 0.5], plus a Text "selected: grass"})`.
- **System `Map`:**
  - owns `Cell` (`i`, default 0);
  - `onInit`: `sysData.map` is 280 dots, `sysData.selected` is `"grass"`, and it makes the 280 cell entities (Position, Viewport, Simple2DObject `empty`, Cell `i`);
  - `onLoad`: recolours every cell from `sysData.map`;
  - `onEvent("OnButton")`: sets `sysData.selected` and the palette text;
  - `onDelta`:
    - while `isMouseDown(MOUSE_LEFT)`, the cell under `mousePosition()` (floor, bounds-checked) is set to the selected char in `sysData.map`, and its entity is recoloured. The cell entity is found from a table index→id rebuilt in `onInit`/`onLoad` into `sysData` keys `c<i>`;
    - `E` (an edge on `isKeyPressed(KEY_E)`, the last state kept in `sysData.eDown`) writes `map.json`: `{width: 20, height: 14, tiles: [names row by row]}`, through `json.stringify` + `file.writeFile`, and shows "saved map.json" in the palette text.
  - Saved (default).
- [ ] **Step 1: First run** with `--quit-after 3`. Paint by sending `MouseLeftClick` input: not possible headless without XTest. Instead, add a temporary `onInit` block that paints a known pattern through the same `paint(i, char)` function: the four corners, a row of water. Screenshot. Expected: the pattern shows; the palette shows the five buttons and the text.
- [ ] **Step 2: Second run,** with the temporary block removed: the pattern comes back from the save (screenshot).
- [ ] **Step 3: Export.** A temporary `onInit` call to `exportMap()`, then `cat samples/tiles/map.json`. Expected: the same pattern as names. Remove the temporary lines and `save/` and `map.json`.
- [ ] **Step 4: Button check.** A temporary `onInit` `sendEvent("OnButton", "name", "water")`. Expected: the text says "selected: water" (screenshot). Remove it.
- [ ] **Step 5: Commit** "Columba: the tiles sample".

---

### Task 4: The atlas sample

**Files:** Create `/examples/Columba/samples/atlas/main.pg`.

**Interfaces:**
- **Arguments:** `args[0]` is the image, `args[1]`/`args[2]` the frame size (default 16).
- **Without an image:** the window shows `usage: columba samples/atlas/main.pg <image.png> [frameWidth frameHeight]`, and nothing else happens.
- **With an image:**
  1. `imageSize` and `loadGridAtlas("atlas", path, w, h)`, then `setTitle("Atlas: <file name>")`.
  2. Scale 3, halved until the grid fits in 1600×1000. Window size = columns·w·scale × rows·h·scale + 48.
  3. A `Texture2D` entity per frame (`atlas.<i>`) at its place; a label at the bottom, "Click a frame to see its id".
  4. A system `Picker` (`noSave`) that owns `Geometry`, with `onEvent("OnMouseClick")`: the frame under the click → label `id <i>  (column <c>, row <r>)`.
     - Hooks don't see `main.pg`'s variables, so `main.pg` attaches the geometry to one entity, after building `Picker`, as a `Geometry` component (`frameW`, `frameH`, `cols`, `count`, `scale`, `labelId`).
     - The handler reads it with `getEntities("Geometry")`.
- [ ] **Step 1: Run** `columba samples/atlas/main.pg "res/ext/Item Icons/Items.png" 16 16 --quit-after 3` from the repo root (with the path made absolute). Screenshot: the frames are laid out in a grid at their places, and the label is shown.
- [ ] **Step 2: Click check:** a temporary `sendEvent("OnMouseClick", "x", <centre of frame 5>, "y", ..., "button", 1)` from main.pg. Expected: the label reads `id 5 ...` (screenshot). Remove it.
- [ ] **Step 3: No-argument run:** the usage text shows (screenshot).
- [ ] **Step 4: Commit** "Columba: the atlas sample, AtlasPicker in PgScript".

---

### Task 5: README and regression

- [ ] **Step 1: README.**
  - The Samples section gets the three new samples, with how to run them and what each shows.
  - The Modules table: `renderer` gains `imageSize`, `loadGridAtlas`.
  - A paragraph on `args`.
- [ ] **Step 2: Full regression:** `make -j4 t1 test_compiler test_chronicle Columba && ./t1 && ./test_compiler && ./test_chronicle`.
- [ ] **Step 3: Commit** "Columba: the samples documented".
