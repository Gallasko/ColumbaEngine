# AOT experiment (2026-12-01)

Hand-written C++ versions of three PgScript loops, to measure what compiling hot loops to C++
could give before building it. Design that followed:
/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md

- `aot_bench.cpp`: for each loop, an untyped version (boxed values, the VM's own kernels, no
  dispatch), a typed one (ints and floats unboxed, PgScript's rules kept) and plain C++.
  `registerAotNatives(vm)` defines them as natives.
- `bench_pi.pg`, `bench_matmul.pg`, `bench_boids.pg`: run the interpreted function and each native,
  alternating, best of N, and check the results are bit-identical. Arguments: size, then rounds.

How it was built: a `git archive` of 9cd6e701 with a copy of `/examples/PgCompiler/application.cpp`
calling `registerAotNatives(vm.get())` after `defineNative("log", ...)`, linked as a target like
`PgCompilerBootstrap`. Not wired into this repo's CMake.

Results (pinned with `taskset -c 3`, best of 5-7, speedup over the O3 interpreter):

| Loop | untyped | typed | typed + no overflow checks | plain |
|---|---|---|---|---|
| `bench_pi.pg 5000000 7` | 4.8-5x | 24.5x | | 24.5-26x |
| `bench_matmul.pg 150 5` | 2.3x | 9.5x | 18x | 28x |
| `bench_boids.pg 4000 7` | 1.8x | 5.8x | | 9x |

Measured while float literals were read with `std::stof`: `COHESION` and `EPSILON` in
`aot_bench.cpp` are `0.8f` and `0.0001f` widened to match. With `std::stod` they must be plain
`0.8` and `0.0001` again.
