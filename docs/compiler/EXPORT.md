# Exporting a script as an executable

`PgCompilerBootstrap --export <out> script.pg` writes `<out>`: one executable that runs the script with nothing else installed.

```
cd release
./PgCompilerBootstrap --export /tmp/day2 ../test/pgcompiler/examples/adventofcode2026/day2/part2.pg
/tmp/day2 any arguments
```

The export takes a few seconds: it compiles the script, writes C++ for its `native fun`s, then builds and links the executable.

## What is in the executable

- The compiled program, with every `import` already merged in. The script and its libraries are not read at run time.
- The VM and the engine's minimal modules (the ones `PgCompilerBootstrap` has).
- The C++ of each `native fun` that could be written as C++.
- The optimization level: `-O0` to `-O3` given to the export are kept; the default is `-O3`.

The executable prints what `PgCompilerBootstrap script.pg args...` prints, minus the "bytes per Value" line and the log lines. `getArg(0)` is the executable, `getArg(1)` is the script path as you gave it to `--export`, `getArg(2)` onward are the arguments you pass. It exits 0 when the program ran and 1 on a runtime error or a failed start.

The export command itself exits 1 whenever it writes no `<out>`, and 0 when it does.

## What is not in it

- Data files. The script reads them from where it runs, as before.
- Other platforms. Linux only, built with the compiler your build tree was configured with.
- The Columba form (windows, scenes, `columba` projects). Only plain scripts.

## Natives that stay interpreted

A `native fun` the C++ writer can't handle still works: it runs as bytecode inside the executable. The last lines of the export name each one and why:

```
native fun 'g' stays interpreted (script.pg:1: has no typed AST form)
```

The file named is the one the native is in: the script, or the module it imports.

A module the script imports from a `.pgc` (an `import "lib"` finds `lib.pgc` next to `lib.pg` and prefers it) is already bytecode: its natives have no typed form left, so none of them is written as C++. The export says so after the natives, one line per module:

```
module 'lib' was loaded from sub/lib.pgc: its native funs stay interpreted (delete the .pgc to compile them)
```

A native that was compiled to C++ but is missing from the executable stops it at start, naming the native.

## What an export refuses

It writes nothing and exits 1 when:

- the script does not compile, or a `native fun` is refused by the typer (its message is shown);
- the input is a `.pgc` (an export takes a `.pg`), there is no script, or it can't be read (`cannot read <script>`);
- `--export` has no output file, or the output is the script itself;
- it is combined with `-c`, `-o` or `--typed-natives`;
- the directory of `<out>` does not exist;
- the engine changed since `PgCompilerBootstrap` was built (see below);
- `PgCompiler` is used: it has the full engine's modules, so only `PgCompilerBootstrap` exports.

If the C++ compiler or the linker fails, the export prints its output and the name of a `pg_export_*` directory in the temporary directory. The files stay there to look into (`payload.cpp`, `natives.cpp`, their `.o` and `.d`). On success the directory is deleted.

Replacing an existing `<out>` is safe: the new executable is copied next to it and renamed over it, so a failure leaves the old one as it was, and an old one that is running can be replaced.

## Settings

- `PG_EXPORT_CXX=<compiler>` builds with that compiler instead of the one recorded for the build tree.
- `PG_EXPORT_INFO=1`, set when you run the executable, prints how each native runs as the program defines it (`native fun 'name': C++`).

## Build tree only

The export uses the toolchain, flags and libraries CMake recorded in the build tree (`export/pg_export_toolchain.h`) and links against its `PgScriptHost` and `ColumbaEngineMinimal` libraries. It works from that tree: move or delete it and exports fail.

After editing the engine, rebuild `PgCompilerBootstrap` (`make PgCompilerBootstrap` in the build tree) before exporting. An export checks first that the libraries are not newer than `PgCompilerBootstrap`, and, once the payload and the natives are compiled (before the link), that none of the headers that compile read (listed by `-MMD`) is newer than the libraries. A header the export does not read, a UI or renderer one say, does not count. Otherwise it writes nothing and says:

```
the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap
```

The executable itself has no such need; it links the C++ runtime statically (`-static-libstdc++ -static-libgcc`) and can be copied to another Linux machine with a compatible libc.
