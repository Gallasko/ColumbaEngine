# Boids Series Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** One Columba program, `boids-steps`, whose flock step is switched live between naive, grid and native fun with the step's own time on screen; a desktop bench mode and a measurement table; the program on the site; three Writer ideas for the articles.

**Architecture:** The engine gains `clockMs()` in the `window` module (steady clock, desktop and web). The sample splits today's boids code into a shared module and three step files with distinct function names; `main.pg` owns the `Flock` system, calls the chosen step between two `clockMs()` reads, and shows a running mean. A bench mode from `args` prints a seeded, fixed-step mean for the README table.

**Tech Stack:** C++ (engine native, gtest `t1`), PgScript (`columba` program), `columba --export` / `--export-web --no-threads`, Astro site (AstroTest), the Writer CLI (`article`).

**Spec:** `/docs/superpowers/specs/2026-12-09-boids-series-design.md` (approved, 7f0c6dd6)

## Global Constraints

- Code comments are ASCII only: no em dashes, arrows or multiplication signs.
- Commits: no `Co-Authored-By` line. Commit only the files the task names (parallel sessions share the tree; never `git stash`, never `git add -A`).
- Builds are the user's: give the command (`make <target>` in `/release`, no `-j`), and wait for the result unless the user allows `-j4`.
- Steps are named `naive`, `grid`, `native` (args and overlay), functions `naiveStep(dt)`, `gridStep(dt)`, `nativeStep(dt)`.
- Counts in the table: 100, 500, 2,000, 8,000. Bench: seeded flock, fixed 1/60 s step, mean of steps 51..350.
- Start: step `grid`, 500 boids. A click adds 50; a key adds 500. Every number published names the machine, the count, and that it is the flock's step alone.
- The old `boids` and `boids-native` samples are not changed.
- No other engine change than `clockMs()`.

## Review Focus

1. The optimizer moving, merging or dropping a `clockMs()` call (O3 is the default): two reads around work must differ. Task 1 pins it.
2. A click on a step button also arrives as `OnMouseClick`: it must not spawn 50 boids. Task 2 pins it (clicks in the top band are ignored).
3. A held key repeating the switch or the add-500 every pass (`onDelta` runs faster than frames): one action a press. Task 2 pins it (edge from `sysData`).
4. `flockStep` falling back to interpreted in the export because its constants and `cellKey` now come from `boids.pg`: the export's report must say it is compiled. Task 5 pins it.
5. The three steps drifting apart in behaviour: after one seeded step their position checksums agree. Task 3 pins it.

---

### Task 1: `clockMs()` in the window module

**Files:**
- Modify: `/src/Engine/Systems/windowmodule.h` (after `timings`, line ~100; module comment line 13)
- Test: `/test/programapi.cc` (after `timings_are_what_the_window_measured`, line ~539)
- Modify: `/examples/Columba/README.md` (Modules table `window` row, line ~95; a sentence after the Timings table)

**Interfaces:**
- Produces: script native `clockMs()` -> float, milliseconds from `std::chrono::steady_clock`, meaningful only as a difference; any argument raises `"clockMs expects no argument"`.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(program_api_test, clock_ms_moves_with_time)
{
    MockLogger logger;
    WindowRequests requests;
    auto vm = std::make_unique<VM>();
    vm->addNativeModule("window", WindowModule{&requests});

    ASSERT_EQ(vm->interpretFromText("import \"window\"\nvar a = clockMs()\n"), InterpretResult::OK);
    const double a = AS_DOUBLE(vm->findGlobal("a"));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ASSERT_EQ(vm->interpretFromText("import \"window\"\nvar b = clockMs()\n"), InterpretResult::OK);
    const double b = AS_DOUBLE(vm->findGlobal("b"));

    EXPECT_GE(b - a, 19.0);
    EXPECT_LT(b - a, 5000.0);
}

// Two reads around work in one script: the optimizer keeps both, in place
TEST(program_api_test, clock_ms_reads_around_work_differ)
{
    // script: a = clockMs(); a loop of 3,000,000 adding i into a global `sum`; b = clockMs()
    // EXPECT_GT(b - a, 0.0); EXPECT_GT(sum, 0)
}

TEST(program_api_test, clock_ms_takes_no_argument)
{
    // script: "import \"window\"\nvar a = clockMs(1)\n" -> InterpretResult::RUNTIME_ERROR
}
```

- [ ] **Step 2: Run, see them fail**

Run (user): `make t1` in `/release`, then `./t1 --gtest_filter='program_api_test.clock_ms*'`
Expected: compile error or FAIL, `clockMs` undefined.

- [ ] **Step 3: Implement `clockMs` in `WindowModule`**

`addNativeFunction("clockMs", ...)` with no spec (an unspecced host native is unknown to the optimizer, so it is never moved or dropped), returning `makeDoubleValue` of `steady_clock::now().time_since_epoch()` in milliseconds as a double. Doc comment on the native: "clockMs() gives a steady clock in milliseconds, for timing: only the difference of two reads means something". Add "and a clock" to the module comment.

- [ ] **Step 4: Run the tests, see them pass**

Run (user): `make t1`, `./t1 --gtest_filter='program_api_test.*'`
Expected: all PASS.

- [ ] **Step 5: README**

`window` row: `setTitle`, `setSize`, `setClearColor`, `size`, `timings`, `clockMs`. After the Timings table: "`clockMs()` reads a steady clock in milliseconds, on the desktop and the web; take two reads and subtract to time a piece of a script. On the web browsers round it to about 0.1 ms."

- [ ] **Step 6: Commit**

```bash
git add src/Engine/Systems/windowmodule.h test/programapi.cc examples/Columba/README.md
git commit -m "window: clockMs(), a steady clock in milliseconds for timing a script"
```

- [ ] **Step 7: Ask the user to rebuild** `make Columba` in `/release` (Tasks 2-4 run it). The web runners (`make ColumbaWebRunner` in `/em-nothreads`, `/em`) are needed by Task 5.

---

### Task 2: the `boids-steps` sample, steps switched live

**Files:**
- Create: `/examples/Columba/samples/boids-steps/boids.pg` (shared)
- Create: `/examples/Columba/samples/boids-steps/grid.pg`, `native.pg`, `naive.pg`
- Create: `/examples/Columba/samples/boids-steps/main.pg`

**Interfaces:**
- Consumes: `clockMs()` (Task 1).
- Produces:
  - `boids.pg`: the constants (`RADIUS`, `SEPARATION_RADIUS`, `SEPARATION`, `ALIGNMENT`, `COHESION`, `MIN_SPEED`, `MAX_SPEED`, `SIZE`), `headingColour(angle)`, `spawn(n, x, y, spread)`, `cellKey(cx: int, cy: int): int`; copied from `/examples/Columba/samples/boids-native/flock.pg` unchanged.
  - `grid.pg`: `gridStep(dt)` = `boids/flock.pg`'s `step`, renamed, body unchanged.
  - `native.pg`: `native fun flockStep(...)` (signature as in `boids-native/flock.pg`) and `nativeStep(dt)` = that file's `step`, renamed.
  - `naive.pg`: `naiveStep(dt)`.
  - `main.pg`: `sysData.step` in `"naive" | "grid" | "native"`, `stepTimes` (last 30 step times).

- [ ] **Step 1: Shared module and the two existing steps**

Split as above; each step file imports `"boids"` and the native modules it uses. Comments at the top of each file say what the step is and which article it belongs to.

- [ ] **Step 2: `naiveStep(dt)`**

`gridStep`'s body with the grid gone: the neighbour loop is `for (var j = 0; j < n; j++)` over every boid, the boid itself included and taken out after the loop exactly as `gridStep` does, so the two steps differ only in which `j` they visit. Same read, same write-back, same colour rule.

- [ ] **Step 3: `main.pg`**

From `boids/main.pg`, with:
- `START = 500`, `sysData.step = "grid"`.
- `onDelta`: `var t0 = clockMs()`, then the chosen step with `deltaTime`, then push `clockMs() - t0` into the last 30 step times (cleared on a switch).
- Overlay every 0.5 s, large (scale about 0.7): the step in words (`naive` "1  Everyone checks everyone", `grid` "2  Only look nearby", `native` "3  Compiled native fun"), the boid count, "flock step X.X ms" (the mean of the kept times). A smaller second line keeps today's `timings()` text.
- Keys: `KEY_1`/`KEY_2`/`KEY_3` choose the step, `KEY_A` adds 500 (`spawn(500, centre, 300.0)`), each once a press: the `tiles` sample's pattern, `isKeyPressed` compared with the last value in `sysData`.
- Buttons through `buildTree`, a horizontal panel at y 44 under the overlay: `1 Everyone`, `2 Nearby`, `3 Native`, `+500`; `onEvent("OnButton")` acts on `event.values.name`.
- `OnMouseClick`: clicks with `y < 90` (the overlay and buttons band) spawn nothing; others spawn 50 as today.

- [ ] **Step 4: Smoke run**

Run: `release/columba --quit-after 5 examples/Columba/samples/boids-steps/main.pg`
Expected: exit 0, no error lines.

- [ ] **Step 5: The user checks by hand** (a window is the user's to look at): keys 1/2/3 switch and the step time jumps; `A` adds 500 once per press, even held; a button press switches without spawning; a click below the band spawns 50.

- [ ] **Step 6: Commit**

```bash
git add examples/Columba/samples/boids-steps/*.pg
git commit -m "Columba boids-steps: naive, grid and native steps switched live, the flock's step time shown"
```

---

### Task 3: bench mode

**Files:**
- Modify: `/examples/Columba/samples/boids-steps/main.pg`

**Interfaces:**
- Consumes: `args` (desktop `columba` and desktop exports; empty on the web).
- Produces: `columba main.pg <count> <naive|grid|native> --bench` prints one line and keeps the window open (the run is ended by `--quit-after` or `COLUMBA_QUIT_AFTER`; `main.pg` imports no `os`, which the web export refuses).

- [ ] **Step 1: Bench mode**

With `--bench` among `args`: `randomSeed(1)` before the spawn of `<count>` boids, buttons and keys off, `dt = 1.0 / 60.0` each `onDelta`. After step 1 print `checksum <step> <count>: <sum of every x + y, 4 decimals>`. After step 350 print:

```
bench <step> <count> boids, window <w>x<h>: <mean> ms a flock step (mean of steps 51..350)
```

then step no more. A step over 1,000 ms prints `bench <step> <count> boids: over 1 s a step` and stops. Without `--bench`, `args` may still give the count and the step.

- [ ] **Step 2: The steps agree**

Run, for each step: `release/columba --quit-after 30 examples/Columba/samples/boids-steps/main.pg 500 <step> --bench`
Expected: three `checksum` lines with the same value (`naive`, `grid`, `native`), and three `bench` lines.

- [ ] **Step 3: Commit**

```bash
git add examples/Columba/samples/boids-steps/main.pg
git commit -m "Columba boids-steps: a bench mode, seeded at a fixed step, and a checksum the three steps share"
```

---

### Task 4: the measurement table

**Files:**
- Create: `/examples/Columba/samples/boids-steps/README.md`

- [ ] **Step 1: Desktop runs** (the machine named from `lscpu`, the `/release` build)
  - `naive` and `grid` with `columba` at 100, 500, 2,000, 8,000.
  - `native` from a desktop export: `release/columba --export /tmp/boids-steps-desktop examples/Columba/samples/boids-steps/main.pg`, then `COLUMBA_QUIT_AFTER=60 /tmp/boids-steps-desktop/boids-steps/boids-steps <count> native --bench`; check the export's report says `flockStep` compiled.
  - `release/columba/boids-cpp <count> --bench` at the same counts.

- [ ] **Step 2: README**

How to run, the keys and buttons, the bench command lines above, and the table: rows naive / grid / native fun (desktop export) / C++ by hand, columns the four counts, cells in ms a flock step. Notes under it:
- `native` run by `columba` is bytecode, so it shows the grid's time; only an export compiles it.
- `boids-cpp` times the Flock system's task, a little more than the step alone.
- A web column for the author's overlay readings (Chrome, a real GPU), labelled as live readings, empty until the author fills it.
- The sample was written with the grid; the naive step was written for the series.

- [ ] **Step 3: Commit**

```bash
git add examples/Columba/samples/boids-steps/README.md
git commit -m "Columba boids-steps: README and the desktop measurements"
```

---

### Task 5: the demo on the site

Needs the web runner rebuilt in `/em-nothreads` (Task 1 Step 7).

**Files:**
- Replace: `/home/corse/Documents/AstroTest/public/demos/boids/` (the export)
- Keep: its `cover.png`; update its `metadata.json`

- [ ] **Step 1: Keep the site's files**: copy `metadata.json` and `cover.png` out of `public/demos/boids` (the export replaces the folder).

- [ ] **Step 2: Export**

Run: `release/columba --export-web --no-threads /home/corse/Documents/AstroTest/public/demos/boids examples/Columba/samples/boids-steps/main.pg` (the out-folder form as the `boids-native` export used on 2026-12-09)
Expected: the report says `flockStep` compiled to wasm. If it says interpreted, give `native.pg` its own copy of `cellKey` and export again.

- [ ] **Step 3: Put back** `cover.png`; `metadata.json` description: "A flock of 500 boids flying by separation, alignment and cohesion. Press 1, 2, 3 (or the buttons) to switch how the flock is stepped: everyone against everyone, only nearby, a native fun compiled to WebAssembly; the flock's step time is on screen. A adds 500, a click adds 50." Other fields unchanged.

- [ ] **Step 4: Check in headless Chrome** (playwright, the folder served over http): the page loads, the overlay shows "2  Only look nearby"; after pressing `1`, `2`, `3` (each held 150 ms) the name follows and the console logs no error.

- [ ] **Step 5: Commit in AstroTest** (not deployed; the user runs `npm run deploy`)

```bash
git -C /home/corse/Documents/AstroTest add public/demos/boids
git -C /home/corse/Documents/AstroTest commit -m "Demos: boids, steps switched live (naive, grid, native fun) with the flock's step time"
```

---

### Task 6: the three Writer ideas

**Files:** the Writer's ideas state in AstroTest (written by the CLI).

- [ ] **Step 1: Add the ideas** from `/home/corse/Documents/AstroTest`, with `article` as aliased in `/tools/writer/README.md`:

```
article idea "Boids, part 1: an entity that flies" "<notes>"
article idea "Boids, part 2: only look nearby" "<notes>"
article idea "Boids, part 3: let the compiler write the C++" "<notes>"
```

Notes from the spec's "The series" items 1-3, plus: the demo is `/demos/boids`, the numbers are in `/examples/Columba/samples/boids-steps/README.md`, part 2's side stories (`018f7295`, `5fcaf927`, `8aa19ed1`), and that the sample was written with the grid.

- [ ] **Step 2: Check**: `article ideas list` shows the three as accepted. Nothing to commit in PgEngine; tell the user `article story <id>` on part 1 is theirs to start.
