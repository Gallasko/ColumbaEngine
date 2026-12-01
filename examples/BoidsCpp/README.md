# boids-cpp

The boids sample of `columba` (`examples/Columba/samples/boids`) written in C++, to compare the two. It keeps everything but the language the same:
- the rules and constants;
- the grid of 40 px cells;
- the entities (`Position`, `Viewport`, `Simple2DObject` and a `Boid` component);
- the component writes;
- the window size;
- the engine files and setup.

```
boids-cpp [count] [--bench]
  count     the boids at first (2000)
  --bench   a seeded flock stepped by a fixed 1/60 s: prints the mean step of steps 51..350, then closes
```

Build the `BoidsCpp` target. It builds `columba` too and lands next to it in `columba/`, whose engine files it reads. The stats line shows the C++ step time beside the window's `timings()`, and a click adds 50 boids.

## Measured

Measured on 2026-12-01, on the machine the samples were written on, in the `/release` build. Both binaries were timed in the same way, around the "Flock" system's task in the ECS, over steps 51 to 350 of a seeded run at a fixed step.

| | 2,000 boids | 8,000 boids |
|---|---|---|
| C++ | 1.4–1.6 ms a step | 12.9 ms |
| PgScript (`flock.pg`, `-O3`) | 13.3–14.0 ms a step | — |

PgScript is about 9 times slower here. The two flocks do not start from the same random numbers, but they have the same count and the same density. In the script, about an eighth of a step is `getEntities` building a table and component proxies for each boid. The rest is mostly the interpreter running the neighbour loop, about 80,000 candidate pairs a step.
