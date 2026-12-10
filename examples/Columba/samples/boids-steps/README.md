# boids-steps

One flock, three ways of stepping it, switched while it flies. It's the demo of the boids series on columbaengine.org.

| Step | File | How a boid finds its neighbours |
|---|---|---|
| 1 naive | `naive.pg`, `naiveStep` | it checks every boid of the flock |
| 2 grid | `grid.pg`, `gridStep` | it checks the nine grid cells around its own |
| 3 native | `native.pg`, `nativeStep` | as the grid, with the neighbour loop as `native fun flockStep`, the flock kept in lists and each pair checked once |

`boids.pg` holds what the three share: the constants, `spawn`, the colour of a heading, `cellKey`. It also holds `flockStep`, because a native fun is typed from the file it's written in, and it reads those constants. The three steps give the same flock: after one seeded step their checksums are equal.

The sample was first written with the grid (`samples/boids`). The naive step was written for the series.

```
columba examples/Columba/samples/boids-steps/main.pg
```

- `1`, `2`, `3` or the buttons choose the step;
- `A` or `+500` adds 500 boids;
- a click below the buttons adds 50 where it lands.

The top line shows the count and the flock's step time. That time comes from `clockMs()` read before and after the step, averaged over the steps of the last half second. It's the step alone: not the ECS pass, not the frame. Under it are the step's name, the buttons and the window's `timings()`. Each line is scaled down to fit a narrow window, and the buttons fit a 360 px phone held upright.

On the desktop, `args` choose the start: `main.pg 2000 naive` starts 2,000 boids on step 1.

## Bench

```
columba --quit-after 60 main.pg <count> <naive|grid|native> --bench
```

- The flock is seeded, and each step is a fixed 1/60 s.
- After step 1 it prints a checksum of the positions; after step 350, the mean step time of steps 51..350.
- A step over 1 s stops the bench there.
- `--quit-after` closes the window afterwards (`main.pg` imports no `os`, which a web export refuses).

`columba` runs a native fun as bytecode, so step 3 is measured from a desktop export, where `flockStep` is C++ (its console says `native fun 'flockStep': C++`):

```
columba --export /tmp/boids-steps-desktop examples/Columba/samples/boids-steps/main.pg
COLUMBA_QUIT_AFTER=60 /tmp/boids-steps-desktop/boids-steps <count> native --bench
```

The C++ row is `boids-cpp <count> --bench` (`examples/BoidsCpp`): the same flock written by hand in C++.

## Measured

Measured on 2026-12-10 on an Intel i7-1185G7 (8 threads), Linux, the `/release` build, window 1280x720. Each number is the flock's step alone, in ms: the mean of steps 51..350 of a seeded run.

| Step | 100 boids | 500 | 2,000 | 8,000 |
|---|---|---|---|---|
| 1 naive (`columba`) | 0.57 | 7.57 | 105.8 | over 1 s |
| 2 grid (`columba`) | 0.46 | 2.24 | 10.67 | 86.4 |
| 3 native fun (desktop export) | 0.16 | 0.63 | 2.31 | 20.4 |
| C++ by hand (`boids-cpp`) | 0.05 | 0.29 | 1.41 | 12.6 |

- In step 3 only `flockStep`, the neighbour loop, is C++. The rest of `nativeStep` is bytecode, so it keeps the flock in lists from one frame to the next: reading every boid's components each frame cost more than `flockStep` itself. It reads them again only when boids were added or another step moved them, and leaving step 3 writes the velocities back.
- `flockStep` checks each pair of boids once: a boid looks at the boids after it in its own cell and at four of the eight cells around it, and a pair within `RADIUS` adds to the sums of both. Steps 1 and 2 check each pair from both sides.
- `boids-cpp` times the Flock system's task in the ECS, which is a little more than the step alone.
- Steps 1, 2 and the C++: one run each, expect a few percent between runs. Step 3: the median of five runs, as its runs spread by up to 40%.

Step 3 was made faster twice after its first version (desktop export, ms, the median of five runs; three at 8,000 for the first version):

| Step 3 | 100 boids | 500 | 2,000 | 8,000 |
|---|---|---|---|---|
| first version: every boid's components read into lists each frame | 0.37 | 1.57 | 6.64 | 33.7 |
| the flock kept in lists from one frame to the next | 0.14 | 0.69 | 3.13 | 22.0 |
| each pair of boids checked once | 0.16 | 0.63 | 2.31 | 20.4 |

- Keeping the lists removed the reading, which took more than `flockStep` itself.
- Checking each pair once halves the distance checks, but a neighbour found now also writes to the other boid's sums, held in lists. At 8,000 boids each boid has many neighbours, so those writes take back most of what the halved checks saved.
- Building the grid from the kept lists is slower than from lists filled the same frame: about 6 ms at 8,000 boids against 1.6. Not explained yet.

On the web the step time is read live from the overlay (Chrome, a real GPU), not seeded:

| Step | 500 boids | 2,000 |
|---|---|---|
| 1 naive | | |
| 2 grid | | |
| 3 native fun (wasm) | | |
