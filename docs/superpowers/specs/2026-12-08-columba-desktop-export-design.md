# Columba desktop export: a program in, a folder that runs it out, its natives as C++

Date: 2026-12-08
Branch: `Chronicle` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

`columba --export-web` turns a Columba program into a web page with its `native fun`s compiled to wasm
([web export design](2026-12-08-columba-web-export-design.md)). The author wants the same for the desktop:
`columba --export` turns a Columba program into a folder that runs it on the machine's own kind of system,
built with the toolchain of the tree `columba` was built in (`/release` for now), for the current
architecture. Its natives run as native C++, as `PgCompilerBootstrap --export` executables' do.

Today a Columba program runs on the desktop only through the `columba` runner, from its sources, its natives
interpreted (the runner has no C++ for them).

## Goals

1. **One command.** `columba --export <out> path/to/main.pg` (or a program folder) writes the folder `<out>`.
   Nobody edits CMake. A program with no `native fun` exports too.
2. **Natives as C++.** Every `native fun` the C++ writer handles (in `main.pg`, a hook file, a module) runs as
   compiled C++ in the exported program; the others run as bytecode and the export's last lines name them,
   as `--export-web` does.
3. **A folder.** The author's decision (2026-12-08): the export is a folder, not one file:

   ```
   <out>/
     <name>        the executable
     res/ shader/  the engine's files, as release/columba/ has them
     program/      the program's bytecode and assets, no sources
   ```

   It runs from anywhere: `<out>/<name>` (or double-clicked), whatever the current directory.
4. **The current toolchain and architecture.** The export compiles and links with what the tree `columba`
   was built in recorded (`/release`: `/usr/bin/c++`, its flags, its libraries). It makes a program for that
   machine's kind of system only: Linux on this architecture (x86_64 here).
5. **Runs on any recent Linux.** The author's decision (2026-12-08): not only the distro it was made on. The
   C++ runtime is linked statically (`-static-libstdc++ -static-libgcc`, as `PgCompilerBootstrap --export`
   executables are), and so are libpng and zlib (`libpng16.a`, `libz.a` are installed). What the executable
   still takes from the system is only what every Linux desktop has: glibc (`libc`, `libm`, the loader),
   OpenGL through GLVND (`libGLX`, `libOpenGL`, `libGLdispatch`) and X11 (`libX11`, `libXext` and what they
   pull: `libxcb`, `libXau`, `libXdmcp`, `libbsd`, `libmd`). Every other dependency is linked in. glibc is
   the one floor: an export runs on systems whose glibc is as new as the build machine's or newer.
6. **Same behaviour as the desktop runner,** with the program compiled ahead: no source, no compile at start.
7. **Saves survive a re-export.** The author's decision (2026-12-08): re-exporting the same program over
   `<out>` keeps its saves (section 5).

## Non-goals

- **Cross-compiling** (Windows, macOS, another architecture). The current toolchain only.
- **Exporting from a Windows or macOS tree.** My call, from "for now" and the current machine: the export's
  code is POSIX (`/proc/self/exe`, `posix_spawn`); a `columba` built elsewhere refuses `--export` with
  `--export is for Linux builds for now`. A tree built on Windows (the `CMakeLists.txt` MinGW branch) can be
  added later.
- **One file** with everything inside. Turned down by the author for a folder.
- **An installer, a .desktop entry, an icon, an AppImage.** A folder is the product; packing it is the
  author's.
- **Hot reload in the exported program.** It runs bytecode: there is no source to watch.
- **Exporting from an installed engine.** Like `--export` and `--export-web`, from the build trees only.

## Anti-goals

- **A second exporter.** The desktop export is the web export's machinery with a desktop target: the stage,
  the compile of every script and handler program, the natives, the shipped program, the stale checks, the
  install. Duplicating that code would let the two drift.
- **An export that runs only where it was made.** It must not read anything from the repo or the build tree
  at run time (no absolute path into `/release` or the sources baked in).
- **Shipping sources.** As on the web: bytecode and assets only, no `.pg`, no hidden file, no other export.

## How it works today (what this builds on)

- `columba --export-web` (`/examples/Columba/webexport.{h,cpp}`):
  - `programScripts` lists the program's `.pg` files; `stageSources` copies them alone into the temp folder;
    `compileScripts` compiles each to bytecode, gathers the typed natives into `natives.sz` and compiles the
    hook program of each function that can be a handler; `writeShippedProgram` writes `<temp>/program/` (assets,
    `.pgc`, `<file>.handlers/`).
  - `programSource` writes `program.cpp` (a `WebProgram` the runner's `main` reads); `gen_natives.pg` writes
    `natives.cpp`; both are compiled with the toolchain of a record (`WebToolchain`,
    `<tree>/export/columba_web_toolchain.sz`) and linked with `libColumbaWebRunner.a` and `libColumbaEngine.a`.
  - `staleEngineReason` refuses headers newer than the tree's stamp (`export/columba_web_built.stamp`, touched
    by `make ColumbaWebRunner`) or than `columba` itself; `exporter::installFolder` installs `<out>`.
- The web runner library (`ColumbaWebRunnerLibrary`, file `libColumbaWebRunner.a`) is `application.cpp`,
  `runneroptions.cpp`, `webprogram.cpp`, `webmain.cpp`. `webmain.cpp` turns the `WebProgram` into the runner's
  options (`prepareWebRun`), enters `/program` and runs `ColumbaApp` with the engine root `/engine`.
- The desktop `columba` (`/examples/Columba/main.cpp`): finds its engine root next to its binary
  (`findEngineRoot(executableDir(), cwd, defaultFontPath)`), enters the program's folder, makes `save/` there,
  runs `ColumbaApp`. On the desktop `ColumbaApp` registers the `os` module and a script watcher (hot reload).
- Desktop link (`/release/CMakeFiles/Columba.dir/link.txt`): `/usr/bin/c++` with the tree's flags, then
  `libColumbaEngine.a`, `libSDL2main.a`, `libSDL2_mixer.a`, `libSDL2_net.a`, `libSDL2.a`, `-lm -pthread`,
  `libglew.a`, `libXext.so`, `libX11.so`, `libfreetype.a`, `libz.so`, `libpng.so`, `libGLX.so`, `libOpenGL.so`.
  The X11, GL, libpng and zlib libraries come from the system: the export runs on machines that have them.
- `PgCompilerBootstrap --export` records its toolchain as a generated header
  (`/release/export/pg_export_toolchain.h`); the web export records it as `.sz`.

## Approaches

- **A. Link every export, as the web export does (chosen by the author).** `/release` builds a desktop runner
  library and writes a toolchain record; each export compiles `program.cpp` and `natives.cpp` and links them
  with the runner, the engine and its libraries into `<out>/<name>`. One path for both targets; natives inside
  the executable, nothing to match at start-up. Each export pays a full link.
- **B. A prebuilt runner, the natives as a shared library.** Faster exports (only `natives.cpp` compiled), but
  the runner must export the engine's symbols to the `.so` and the two must come from the exact same build:
  a mismatch is easy and its crashes hard to read. A second path, unlike the web. Turned down.

## What gets built

### 1. The command

```
columba --export <out> [-O0..-O3] [--temp DIR] [--verbose] <main.pg | program folder>
```

- `--export` and `--export-web` are refused together (`--export and --export-web cannot be used together`).
- `--no-threads` with `--export` is refused (`--no-threads is an option of --export-web`): the desktop build
  has threads.
- `--temp` and `--verbose` mean what they mean for `--export-web`, and need one of the two exports (their
  current refusal names both: `--temp needs --export or --export-web`).
- `--quit-after`, `--no-watch` and program arguments are refused with `--export` as with `--export-web`.
- Exit 0 when `<out>` was written, 1 when not (what failed printed), 2 for bad options.
- On success: `Exported <out> (desktop)`, `<n> scripts and <m> handler programs compiled`, then the natives
  that stay interpreted, as `--export-web` prints them.

### 2. One exporter, two targets

`webexport` becomes the exporter of both (the builder may rename the files; `programexport` is my proposal).
What differs by target:

| | web | desktop |
|---|---|---|
| toolchain record | `<tree>/export/columba_web_toolchain.sz`, tree `COLUMBA_WEB_TREE` / `_NOTHREADS_TREE` | `<this tree>/export/columba_desktop_toolchain.sz` |
| runner library | `libColumbaWebRunner.a` | `libColumbaDesktopRunner.a` |
| stamp | `export/columba_web_built.stamp` | `export/columba_desktop_built.stamp` |
| program packed | `--preload-file <temp>/program@/program` | `<temp>/program` copied to `<out>/program` |
| engine files | `--preload-file` pairs | copied to `<out>/res`, `<out>/shader` |
| output | `index.html`, `columba.js/.wasm/.data` | `<name>`, `res/`, `shader/`, `program/` |
| `os` module | refused at export (no page has it) | allowed (the desktop runner has it) |

Everything else is shared as it is: stage, compile, handler programs, natives, shipped program, stale check
against the stamp and `columba`, temp folder rules, install by rename, the out folder rules (`folderPath`,
`reusableDirRefusal` with the marker `.columba_export`; a web export's `.columba_web` marker and a desktop
export's are told apart, so one never overwrites the other).

### 3. The desktop runner, built ahead in `/release`

- **`ColumbaDesktopRunnerLibrary`** (file `libColumbaDesktopRunner.a`), a static library: `application.cpp`,
  `runneroptions.cpp`, `webprogram.cpp` (the program description, shared with the web; the builder may rename
  it), and a new `desktopmain.cpp`. The target `ColumbaDesktopRunner` builds it, then touches
  `export/columba_desktop_built.stamp`, as `ColumbaWebRunner` does.
- **`desktopmain.cpp`**: reads the generated program description; the engine root is the executable's folder
  (`executableDir()`); enters `<exe dir>/program`; makes `save/` there; runs `ColumbaApp` with watch off. The
  words on the command line are the program's `args`; `launchFolder` is the folder it was started from, as
  with `columba`.
- **The record** `/release/export/columba_desktop_toolchain.sz` (the `WebToolchain` struct reused, `engineFiles`
  holding "source@destination" pairs as on the web, destinations relative to `<out>`): the compiler, the
  compile flags (the tree's, plus the runner's definitions and include folders), the link inputs (runner,
  engine, then every library `Columba` links, in its order, with `libpng16.a` and `libz.a` in place of their
  `.so`) and link flags (`-static-libstdc++ -static-libgcc` added; note `ColumbaEngine`'s own
  `-static-libstdc++` is a PRIVATE option of a static library and never reaches a program that links it), and
  the engine files (`examples/Columba/engine/res`, `res/None.png`, the runner's font, `shader/`).
- `Columba` depends on `ColumbaDesktopRunner` (and on `PgCompilerBootstrap`, which writes the natives' C++):
  `make Columba` leaves a tree that can export. (This also settles the web export's deferred minor.)

### 4. What one export does

| Step | Output in the temp folder |
|---|---|
| read the record, check the tree's stamp exists | |
| stage the sources, compile every script and handler program, collect the natives | `stage/`, `natives.sz`, bytecode |
| write the program to ship | `program/` |
| run `gen_natives.pg` (only if a native got C++) | `natives.cpp` |
| write the program description: main script, project, level, size, the executable's name | `program.cpp` |
| compile the two sources with `c++ -MMD` | `.o`, `.d` |
| stale check: headers against the stamp and against `columba` | (refusal: `run make ColumbaDesktopRunner`, or `run make Columba`) |
| link | `<name>` |
| gather the folder: `<name>`, `res/`, `shader/`, `program/`, the marker | `out/` |
| install by rename into `<out>` | |

The executable's name is the program folder's name (`boids-native`), or the project's name when it is a
project without `main.pg`; characters a file name can't hold are replaced by `-` (my call).

### 5. Saves

`<out>/program/save/`, next to the program, as desktop `columba` saves next to `main.pg` (my call; a
per-user folder such as `~/.local/share/<name>` is for later).

**Kept over a re-export** (the author's decision): the install replaces `<out>` whole, so before the old
`<out>` is removed, its `program/save/` is moved into the new folder. Only when it is the same program: the
old `<out>` holds an executable of the same name (my call: a different program's saves are not this one's,
and they go with the old folder). The move happens inside the install's rename steps: if it fails, the
install fails and `<out>` is left as it was, saves included. The web export is unchanged (its saves live in
the browser).

## Constraints

- Same tree as the work: `/home/corse/Documents/PgEngine`, branch `Chronicle`; another session (Android) edits
  the same tree: no stash, stage only one's own hunks.
- ASCII-only comments; data files in the engine's `.sz` format; tools in PgScript or C++.
- `PgCompilerBootstrap --export` and `columba --export-web` keep their behaviour and tests.
- A cross-compiled tree (Android, web) defines no desktop export, as for the web export
  (`if(TARGET PgCompilerBootstrap AND TARGET PgExportCore)`).

## Testing

- **Unit tests** (`t1`, beside the web export's): option parsing and refusals; the target table (which record,
  which marker, `os` allowed); the folder gathered (exe, `res/`, `shader/`, `program/`, no source, no hidden
  file); the executable's name; the saves kept over a re-export; a web marker never overwritten by a desktop
  export and back.
- **End to end:** export `samples/natives` and `samples/boids-native`, run each exported executable from
  another directory for a few seconds and stop it (the exported program takes no runner options: its command
  line is the program's `args`), and check its stdout: `natives sample: started`, `native fun 'shade': C++`
  and `native fun 'flockStep': C++` (the desktop build keeps its INFO logs and Columba's `logManager.pg` shows
  them, so the registry's lines are there with nothing turned on), and the saves surviving a second run and a
  re-export.
- **What it runs on:** `ldd` of an exported executable lists only the libraries of goal 5. Running it on a
  second, older distro (a container with X forwarding, or a second machine) is a manual check the author
  can do once.

## Left to the builder

- File and target names (`programexport`, `desktopmain.cpp`, `ColumbaDesktopRunner`, the record's fields).
- How the record lists every library `Columba` links, in order (CMake has no transitive link list in a
  generator expression in 3.22; a known list of targets with `$<TARGET_LINKER_FILE:...>` and the imported
  libraries' paths is one way). An export of a sample that links and runs is the proof.
- Whether the program description struct is renamed from `WebProgram`.
- How the exported program closes for the end-to-end check (a timeout and a kill is enough).
