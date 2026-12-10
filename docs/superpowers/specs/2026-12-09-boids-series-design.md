# Boids, step by step: a series and its demo

Date: 2026-12-09. Status: design, approved 2026-12-10.

## Why

The author wants visual pieces that bring people to ColumbaEngine: articles on columbaengine.org,
then shorts and posts cut from them. A flock is visual, everyone knows it, and its speed is easy
to show with a number on screen. The series teaches how to build one with the engine and then how
to make it fast, one optimisation a part, each part with a live demo and a measured number.

## What exists

- `/examples/Columba/samples/boids/`: the flock in PgScript. `flock.pg` finds neighbours through
  a grid of RADIUS-sized cells (since the first commit, 7ce9d9ca); `main.pg` owns the `Flock`
  system, spawns 500, adds 50 on a click, and shows `timings()` at the top left.
- `/examples/Columba/samples/boids-native/`: the same flock with the neighbour loop as
  `native fun flockStep` (typed lists in, typed lists out); `step()` reads the components into
  lists and writes the results back. On the desktop `columba` runs it as bytecode; `--export`
  (desktop) and `--export-web` compile it to C++ / wasm.
- `/examples/BoidsCpp`: the same sample written by hand in C++, `boids-cpp [count] --bench`
  (seeded, fixed 1/60 s step, mean of steps 51..350).
- Measured so far (desktop, 2,000 boids, one step of the flock): PgScript grid 11-14 ms, C++ by
  hand 1.5 ms. Web (headless Chrome, software GL): native 33 ms vs bytecode 66 ms.
- The site: `/demos/boids` is the `boids-native` export (`--no-threads`), opened in the demos
  modal as a frame (AstroTest aad25ac). An article embeds a `--no-threads` export in an iframe.
- The Writer (`/tools/writer/`): `article idea` -> `article story` -> `article plan` -> drafts.

## Decisions (the author's)

- Teaching order, not the true history: naive -> grid -> native fun. The naive version was
  never written; it is built for the series. Real moments (below) come in as side stories.
- One program, the steps switched live (approach A): each step its own file, keys switch the
  step while it runs, the overlay shows the step time change. Every part embeds the same demo.
- The `native fun` is the AOT step: PgScript the compiler turns into C++. The hand-written C++
  (`BoidsCpp`) is the ceiling it is compared to, a desktop number, not a demo.
- Demo on the site exported `--no-threads`, 500 boids at start.

## Approaches considered (for the demo)

- **A. One program, steps as modules, keys switch them live.** One export for every part; the
  short is one take ("press 2: 40 ms becomes 3 ms"); main.pg is a little busier. Picked.
- B. One sample folder per step, one export each. Each folder reads alone; no live comparison,
  shorts cut from separate recordings.
- C. Both. Clearest, but every step kept twice.

## The series (my proposal, the author may reshape it)

Three Writer ideas, one article each, in order:

1. **An entity that flies.** An entity, the `Boid` component, the `Flock` system, the three
   rules (separation, alignment, cohesion), every boid checking every other. Ends on the cost:
   fine at 100, crawling at 500; the step time grows with the square of the count.
2. **Only look nearby.** The grid: each boid reads the nine cells around it. The same flock,
   timed at 500 / 2,000 / 8,000. Side stories: the "not at 60 fps" scare that was a timing bug
   (`TickingSystem`, 018f7295), and the two VM instructions made for this loop (5fcaf927,
   8aa19ed1).
3. **Let the compiler write the C++.** `native fun`: typed lists in and out, what the compiler
   turns into C++ / wasm, what stays interpreted (reading and writing the components). Timed on
   the web and as a desktop export, next to the hand-written C++: how close the compiler gets.

## The demo: `/examples/Columba/samples/boids-steps/`

- `main.pg`: the `Flock` system as today (spawn, click adds 50, overlay), plus the step switch:
  keys `1`, `2`, `3` choose naive / grid / native. The overlay names the step in words and shows
  the boid count and the flock's step time large enough to read in a phone-sized video.
- `naive.pg`, `grid.pg`, `native.pg`: one step function each, named `naiveStep`, `gridStep`,
  `nativeStep` and imported plainly (my call: `import "x" as x` is refused for a `.pg` file, a
  test keeps it so, and adding it is compiler work the series does not need). Shared code
  (constants, spawn, colour) in one module they all import. `gridStep` is today's
  `boids/flock.pg` step, `nativeStep` today's `boids-native/flock.pg` step, renamed only.
- On-screen buttons as well as the keys (my call: phones have no keys, and readers coming from
  the shorts are on phones): a press on a button chooses the step and does not spawn boids. A
  key also adds 500 boids at once (my call), so the 2,000 and 8,000 rows can be reached on the
  web without 150 clicks.
- Every embed opens on the same step; each article tells the reader which button to press (my
  call: a page cannot be told a starting step, `args` is empty on the web, and passing the URL
  to `args` is engine work the series does not need).
- All three steps give the same flock behaviour (same rules and constants); a switch keeps the
  boids where they are.
- Starts on step 2 (grid) at 500 boids, so a visitor first sees a smooth flock and presses 1 to
  watch it crawl (my call: a demo that opens crawling looks broken).
- The step time shown is the flock's own step, not the ECS pass or the fps, so the jump between
  steps is the optimisation and not the frame pacing. `main.pg` reads a clock before and after the
  step call and shows a short running mean.

## The clock (engine change, the author's decision)

A script has no clock on the web: `os` is refused there and `window` gives only `timings()`.
The engine gains one:

- A native in the `window` module (`/src/Engine/Systems/windowmodule.h`), next to `timings()`:
  milliseconds as a float from a steady, sub-millisecond clock, meaningful only as a difference.
  Name proposed: `clockMs()`; it takes no argument and raises on one, like `timings()`.
- The same on the desktop and the web (`std::chrono::steady_clock`; on the web it is
  `performance.now()` underneath, which browsers coarsen to about 0.1 ms, fine for steps of
  0.5 ms and up).
- Covered by a test, and listed in the module's docs and the Columba README.
- After it lands the author rebuilds `columba` (`make Columba` in `/release`) and the web
  runners (`make ColumbaWebRunner` in `/em-nothreads` and `/em`): exports are refused until the
  trees match the engine. The demo's export waits for that rebuild.
- The desktop bench mode uses the same clock, so desktop and web time the step the same way.
- Exported `--no-threads` to AstroTest `public/demos/boids` in place of today's (metadata.json and
  cover.png put back after the export, it replaces the folder). The existing `boids` and
  `boids-native` samples stay as they are.

## Measurements

One table the three articles draw from, kept in the sample's README:

- Steps: naive, grid, native fun; plus `boids-cpp` as the ceiling.
- Counts: 100, 500, 2,000, 8,000 (naive stops where a step passes 1 s).
- Desktop: `columba` (bytecode) for naive and grid; `columba --export` for native fun (the only
  desktop run where it is compiled); `boids-cpp --bench`. The desktop runs take a bench mode
  from `args` (count, step, `--bench`): seeded flock, fixed 1/60 s step, mean of steps 51..350,
  the method of `boids-cpp --bench`.
- Web: live readings from the overlay (real frame time, no seed), labelled as such, taken by
  the author in Chrome with a real GPU (my call: a bench mode on the web needs `args` from the
  URL, engine work the series does not need; headless software GL is not representative).
- Every published number names the machine, the count, and that it is the flock's step alone.

## Writer

- Three `article idea` entries with the notes above (the parts' content and side stories).
- `article story` on part 1 first: the moments come from the commits, memory notes and
  transcripts; the author writes the story and answers; then `article plan`.
- Each part's article embeds the demo (`--no-threads` iframe) and its row of the table.

## Goals

- A demo on the site where one key press shows an optimisation's effect.
- Three articles, each teachable alone, each with a measured number.
- Numbers anyone can reproduce from the README.

## Non-goals

- Fixing frame pacing (8 ms ticks, unpaced ECS): the author's separate decision. The overlay
  shows the flock's step time so the series does not depend on it.
- Other engine changes: the clock is the only one; no `import ... as` for `.pg` files, no URL
  parameters into `args`.
- Threads, GPU compute, more than three steps.
- Recording the shorts: the demo is made to be filmed; filming is later.

## Anti-goals

- A number without its setup, or a comparison that mixes setups (bytecode vs native on the
  desktop without `--export` would show no gain and mislead).
- Claiming the history went naive -> grid -> native: the articles teach in that order and say
  the sample was written with the grid.

## Left to the builder

- The overlay's exact layout and wording; how the step switch shows which key is active.
- The shared module's name and what exactly it holds.
- The overlay's running mean (how many steps it averages).
