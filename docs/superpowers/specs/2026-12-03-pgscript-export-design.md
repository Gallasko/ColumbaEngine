# PgScript export: one script in, one standalone executable out

Date: 2026-12-03
Branch: `Chronicle` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

Typed natives ([2026-12-01 design](2026-12-01-pgscript-typed-natives-design.md)) only reach a program
when a CMake target lists its script with `pg_typed_natives(...)` and the target is rebuilt. That
design left "an export build per project" for later. This is that design, first step.

The user wants (2026-12-03) "a pseudo compiler that takes a basic pg script and creates an executable
of it with the natives compiled and the rest in pgc form, so that it can run as fast as possible and
doesn't need any other external tool (standalone)". Command-line scripts come first, with the runtime
`PgCompilerBootstrap` has. The Columba form (window, ECS systems, assets) is a later extension.

## Goals

1. **One command.** `PgCompilerBootstrap --export <out> script.pg` writes the executable `<out>`.
   Nobody edits CMake, and a script with no `native fun` exports too.
2. **Standalone.** `<out>` runs with no `.pg` or `.pgc` file, no engine folder, and no compiler on the
   machine. It can be copied elsewhere and run from any directory.
3. **Same behaviour.** `<out> a b` prints the same thing as `PgCompilerBootstrap script.pg a b` (O3
   is the CLI's default; a flag placed before the script would shift `getArg`), except for the CLI's
   own banner line ("8 bytes per Value…") and log lines. That covers runtime errors, the order of
   output, and `getArg`.
4. **As fast as it can be.** The program is compiled at O3 once, when it is exported. Every
   `native fun` runs as its compiled C++. Nothing is lexed, parsed or optimized when `<out>` starts.
5. **Quick export.** Exporting a script like the AoC 2026 day 2 takes seconds, not a full engine
   build.

## Non-goals (this step)

- **The Columba form.** No window, rendering, ECS systems or assets. That is the next design, and this
  one should not block it (see "Later").
- **Platforms other than Linux.** No Windows, macOS or web exports, and no cross-compiling.
- **Data files.** Files the script opens when it runs (`readFile(path + file)`) are not bundled. Paths
  stay relative to the directory `<out>` is run from, as they are with the CLI.
- **Exporting from an installed engine.** The exporter works from the build tree it was built in.
  A relocatable export needs an install of the minimal engine, which does not exist yet.
- **CPU-specific code** (`-march=native`). It could come later as an option.

## Anti-goals

- **An exported program that behaves differently from the CLI run.** A difference in output or in an
  error message is a bug, as it is for typed natives.
- **A native that quietly falls back to the interpreter.** Two cases, two rules:
  - A `native fun` the compiler leaves interpreted (a body the C++ writer can't handle, which today
    only logs "native fun 'f' stays interpreted", or any export below O3) is **exported anyway, with a
    warning** (user, 2026-12-04). The export ends by listing every `native fun` that stays
    interpreted and why, one line each, after the executable's path, so it is the last thing read.
  - A native whose C++ was generated but that the executable doesn't register is a bug in the
    pipeline, never expected: the executable refuses to start and names it.
- **Exporting writes into the user's tree.** Only `<out>` is written there. Intermediate files go in a
  temporary directory.

## Approaches

Picked by the user, 2026-12-03: **A**.

- **A. The exporter drives the C++ compiler itself.** It compiles the script to `.pgc` bytes, writes
  the typed natives, runs `tools/gen_natives.pg`, writes a small C++ file that embeds the `.pgc`, and
  calls `c++` once. The include paths, flags and library paths it needs were recorded when the
  exporter was built. It takes seconds and needs no CMake. The cost is that those paths point into
  the build tree.
- **B. Generate a CMake project and build it.** The flags would always match the engine's, but CMake is
  needed when exporting, a configure step costs seconds every time, and the installed package only
  covers the full engine.
- **C. A prebuilt runner with the `.pgc` appended to its file.** It needs no compiler, but it cannot
  carry natives, which are the reason for this work. At most it would be a shortcut for scripts
  without `native fun`.

## How it works today (what this builds on)

- `PgCompilerBootstrap` (`/examples/PgCompiler/main.cpp`, `application.cpp`) links
  `libColumbaEngineMinimal.a` plus `osmodule.cpp` and `process.cpp`. `CompilerApp::runFile` sets up
  an `EntitySystem` and a `VM`, adds the `os` module and the `log`, `getArg` and `getArgCount`
  natives, then either compiles a `.pg` or loads a `.pgc` with `VM::interpretFromBytecodeFile`.
- `--typed-natives <file>` writes the typed AST of each `native fun` (`.sz`). `tools/gen_natives.pg
  <typed.sz> <out.cpp> <stem>` turns it into C++ that registers each native in `AotRegistry` by
  `(name, hash)` when the program starts. A define of a native fun compiled at O3 carries its hash,
  and `OP_Native_Or_Closure` swaps in the registered C++ when the define runs. A `.pgc` keeps those
  opcodes, so a loaded `.pgc` gets its natives too.
- A `.pgc` is self-contained except for native modules. Imported `.pg` files are compiled into the
  same program (`parseImportFile`). Native modules (`file`, `string`, `os`…) are listed in
  `chunk.importedModules` and replayed when it loads.
- The generated C++ only needs headers from `/src/Engine` (`aot_runtime.h` includes `Compiler/vm.h`,
  `Interpreter/typespec.h`, `pgconstant.h`) plus glm and taskflow.

## Design

### The command

```
PgCompilerBootstrap [-O0|-O1|-O2|-O3] --export <out> script.pg
```

- The level defaults to O3 for an export. A `native fun` needs O3 to carry its hash, so at a lower
  level its natives are not compiled; the export still succeeds and lists them as interpreted (see
  the anti-goals).
- Both CLI binaries share `application.cpp`, so `PgCompiler` gets the flag too. An export always links
  the minimal engine, whichever binary ran it. So the export compiles the script in a VM set up
  exactly as the exported host sets one up, never in the running binary's own VM. A module the
  executable won't have (`random`, `ui`… from the full engine) is then a compile error at export
  time, not a warning in the executable (my call).
- Steps:
  1. Compile `script.pg` at the chosen level. This gives the `.pgc` bytes and, if the program has
     natives, the typed natives `.sz`. Both are written to a temporary directory.
  2. If there are natives, run `gen_natives.pg` in a fresh VM in the same process, with the same
     arguments the CMake step gives it, to write `natives.cpp`.
  3. Write `payload.cpp`: the `.pgc` bytes as an array, the script's file name, and a list of the
     `(name, hash)` of every native whose C++ was generated (the ones left interpreted carry no hash
     and are not in it).
  4. Run the recorded compiler on `payload.cpp` (+ `natives.cpp`) and link them with the recorded
     libraries into `<out>`.
  5. On success, delete the temporary directory. On failure, keep it, print its path and the
     compiler's output, and exit non-zero.

### The script host library

The run path of `CompilerApp::runFile` moves into a small static library, `PgScriptHost`, that both
the CLI binaries and every exported executable link. It holds:

- the VM and ECS setup the CLI does (`setupVm`, the `os` module, `log`, `getArg`, `getArgCount`,
  the optimization level);
- running a program from source, from a `.pgc` file, and (new) from `.pgc` bytes in memory;
- printing `vm->testOutput` and the result the way `runFile` does now.

`osmodule.cpp` and `process.cpp` move into it. They stay out of the engine libraries, as now: a game
cannot run a command.

The VM gets `interpretFromBytecode(const char* data, size_t size, const std::string& name)`, the
in-memory twin of `interpretFromBytecodeFile` (same import replay, same execution). Deserializing
from a buffer probably reuses what `deserializeCachedBytecode` already does. That is left to the
builder.

### The exported executable

Its `main` is a few lines in `PgScriptHost` (a function the payload's `main` calls):

- It checks that every `(name, hash)` in the payload's list is in `AotRegistry`. If one is missing,
  it prints which and exits non-zero (anti-goal 2).
- It runs the embedded bytes at the recorded level, with `argv` arranged so `getArg` reads as it does
  under the CLI: `getArg(0)` is the executable, `getArg(1)` the script's original file name,
  `getArg(2)` the first argument the user gave. That way a script reads its arguments the same way
  exported or not (my call).
- It exits 0 when the program ran, 1 on a runtime error. (The CLI always exits 0 today. Changing it
  is not part of this.)

### The recorded toolchain

CMake writes a header next to the exporter at configure time (`file(GENERATE)`, since it needs
generator expressions) with everything step 4 needs:

- the compiler (`CMAKE_CXX_COMPILER`), `-std=c++17`, the tree's own `CMAKE_CXX_FLAGS` and release
  flags as they are (they can carry `-DPROFILE` or `-DPG_AUTO_CONVERT_EVENTS_TO_STANDARD`, which
  change `EntitySystem`'s layout, so a fixed list would mismatch the library), `-pthread`, and the
  definitions the minimal engine is built with (`PG_MINIMAL_BUILD`);
- the include directories: `/src/Engine`, glm, taskflow, and any generated directory those headers
  need;
- the libraries in link order: `PgScriptHost`, `libColumbaEngineMinimal.a`, and whatever they need in
  turn;
- the path to `tools/gen_natives.pg`;
- `-static-libstdc++ -static-libgcc`, so `<out>` runs on a Linux machine without the same GCC
  (glibc stays dynamic) (my call).

The exporter needs those libraries built. The CMake target for `PgCompilerBootstrap` depends on
`PgScriptHost`, so building the exporter builds them.

## Testing

- **Same output.** For a set of scripts (with and without `native fun`, with imports of `.pg` files
  and native modules, with `getArg`, and one that raises a runtime error), export, run `<out>` from
  a different directory with the script deleted, and compare stdout and the run's result (OK or
  runtime error) with `PgCompilerBootstrap script.pg`.
- **Natives really run.** For a script with a `native fun`, the exported program's natives are the
  compiled ones. How to observe that (the registry check, a debug variable, a symbol check) is left
  to the builder, but the test must fail when a native falls back.
- **Failures.** A compile error in the script, a typed-natives refusal, and a failing C++ compiler each
  leave no `<out>`, exit non-zero and say why.
- **Interpreted natives.** A `native fun` the C++ writer can't handle, and an export at O2 of a script
  with natives, each produce an `<out>` that gives the same output, and the export's last lines name
  each function left interpreted.
- **Speed.** The AoC 2026 day 2 part 2 and the three AOT benchmark loops, exported vs run by the CLI,
  reported once (not a test).

## Later

- **The Columba form.** The same pipeline with a host library for the runner: the full engine, the
  window, ECS systems, and the engine files (shaders, font) and assets embedded. `PgScriptHost` is
  the CLI's host. The runner's host will be a sibling, not an extension of it.
- **Exporting from an install**, so the exporter can be moved off the build tree.
- **Other platforms**, and `-march=native` as an option.

## Left to the builder

- How the `.pgc` bytes are embedded (a C array, or `.incbin`, if large programs make the array slow to
  compile).
- Reading a `.pgc` from memory, and whether it shares code with `deserializeCachedBytecode`.
- How a test observes that the natives ran.
- Names of files, functions and the temporary directory.
