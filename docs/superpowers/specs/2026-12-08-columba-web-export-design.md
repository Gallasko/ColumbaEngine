# Columba web export: a program in, a web page out, its natives in the wasm

Date: 2026-12-08
Branch: `Chronicle` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

The author wants a PgScript program to run on a web page. A plain command-line script has no use for
a page (nowhere to print, no arguments, no files), so this is for Columba programs: a `main.pg`, its
hook files and its assets, with a window, the ECS and the renderer.

The `native fun`s must be compiled to WebAssembly and linked into the runner, as
`PgCompilerBootstrap --export` links them into a Linux executable today
([export design](2026-12-03-pgscript-export-design.md), [EXPORT.md](../../compiler/EXPORT.md)).
Engine parts may be built ahead of time; the author does not mind that the web build trees must be
built before an export.

The pages go on the author's own site (like Chronicle on AstroTest), either as a page of their own or
inside an article's `<iframe>`.

This replaces section 6 of the [runner design](2026-11-20-pgscript-runner-design.md) (phase 4). That
section planned one generic prebuilt web runner, copied with the program packed beside it, compiling
nothing per export. Compiled natives rule that out: every export links.

## Goals

1. **One command.** `columba --export-web <out> main.pg` writes the folder `<out>`. Nobody edits
   CMake. A program with no `native fun` exports too.
2. **Natives as wasm.** Every `native fun` in the program's scripts that the C++ writer can handle
   (in `main.pg`, a hook file or a module they import) runs as compiled code in the page. The others run
   as bytecode, and the export lists them with the reason, as `--export` does.
3. **Threads by default, `--no-threads` to turn them off.** With threads, the page needs the server to
   send the cross-origin isolation headers. Without them, it runs on any static host and in any frame.
4. **A page of its own, or in an article.** The same page layout serves both: the canvas fills whatever
   holds it. A framed page gets threads only when the page around it is cross-origin isolated too, which
   the site's article pages are not (`/AstroTest/public/_headers` isolates `/demos/*` only). So the
   author's decision (2026-12-08): a threaded export is a page of its own (under `/demos/`); an export
   for an article's `<iframe>` is made with `--no-threads`. One link per export. Turned down: linking
   both trees in every export and picking at load (twice the export time, two `.wasm` sets), and
   isolating the article pages (breaks their other cross-origin content).
5. **Same behaviour as the desktop runner,** apart from what the web leaves out (below).
6. **Shipped compiled.** The export makes the program's bytecode; the page compiles nothing at start.
   Every script ships as its `.pgc` (`main.pg`, the project's scripts, hook files, modules), and so does
   the hook program of every function that can be a handler. The sources are not in the page.
   The author's decision (2026-12-08): the export is where the `.pgc` are made. Handler functions get
   their hook programs compiled at export too, rather than in the page when their system starts.

## Non-goals

- **One save storage for both web builds.** Each keeps what it has: OPFS (WasmFS) with threads,
  IndexedDB (IDBFS) without. The author wants that unified as separate work, later.
- **A desktop export of a Columba program** (an executable with the program inside). Not asked.
- **Command-line scripts on the web** (`PgCompilerBootstrap` programs). No use for a page.
- **A prebuilt runner for programs with no natives.** Every export links. One path, my call: it keeps
  the two kinds of program the same, and the link is the only slow step.
- **Hot reload, the `os` module and `args` on the web.** The web runner has no file watch and no `os`
  (already the case under `__EMSCRIPTEN__` in `/examples/Columba/application.cpp`). `args` is an empty
  list and `launchFolder` is the program's folder.
- **Exporting from a machine other than Linux, or from an installed engine.** Like `--export`, it
  works from the build trees only.
- **A zip for itch.io.** Not the target. The folder is easy to zip by hand.

## Anti-goals

- A native that silently runs as bytecode. Each one that stays interpreted is named.
- A page that fails without saying why: a threaded page that cannot get threads says so and offers its
  own tab.
- CMake run per export. The author turned that down for `--export`.
- Tools in Python (the self-hosting rule). The natives' C++ is written by `/tools/gen_natives.pg`.
- Two exported programs on the same site sharing, or overwriting, each other's saves.

## How it works today (what this builds on)

- `PgCompilerBootstrap --export` (`/examples/PgCompiler/export.cpp`, 572 lines): compiles the script,
  writes `natives.sz` (the typed AST of each native), runs `/tools/gen_natives.pg` on it to get
  `natives.cpp`, writes `payload.cpp`, compiles both with the toolchain recorded at build time in
  `/release/export/pg_export_toolchain.h`, checks that no header the compile read is newer than the
  libraries, links, and installs by rename. `--temp <dir>` and `--verbose` show the steps.
- A native's C++ is found at run time in `aot::AotRegistry` by (name, hash of its typed AST)
  (`/src/Engine/Compiler/aot/registry.h`). One registry serves every VM, so a native in a hook file
  finds its C++ as one in `main.pg` does. A generated `natives.cpp` registers its natives before
  `main`.
- The runner (`/examples/Columba/main.cpp`, `application.cpp`, `runneroptions.cpp`) is built only in
  native trees. It finds its engine files next to its binary, changes into the program's folder, and
  runs `main.pg` (or a `project.sz`).
- The web trees: `/em` (`WEB_THREADS=ON`: `-sUSE_PTHREADS=1`, `-sWASMFS`, save folder on OPFS) and
  `/em-nothreads` (`-DPG_NO_THREADS`, IDBFS save folder). Both build `libColumbaEngine.a`. The minimal
  engine and `PgScriptHost` are native only. Chronicle's web target shows the link flags
  (`WEB_RUNTIME_LINK`, `ALLOW_MEMORY_GROWTH`, `USE_WEBGL2`, `FULL_ES3`, stack sizes, `--preload-file`
  with `--exclude-file=*.pgc`) and the page (`/examples/Chronicle/web/index.html.in`, with a stamp
  on the three files it loads so a cached `.wasm` never meets a newer `.js`).
- The engine mounts its save folder at `"/" + config.saveFolder` (`/src/Engine/engine.cpp:434`).
  Both IDBFS and OPFS are per origin: two programs on one site that mount the same path share it.

## Approaches

1. **`columba --export-web` in C++, reusing the exporter (picked by the author).** The platform-neutral
   parts of `export.cpp` move into a library both binaries link. Each web tree builds the runner as a
   library and records its `em++` toolchain. Desktop `columba` compiles the program, writes the
   natives, compiles and links with `em++`, and packs the folder. It reuses tested machinery (temp
   folder, verbose steps, the stale-engine check, the failure output) and matches `--export`.
2. **A PgScript tool, `/tools/export_web.pg`,** driving `PgCompilerBootstrap --typed-natives`,
   `gen_natives.pg` and `em++` through `os`. It fits the self-hosting rule, but rewrites that machinery
   in script and reads another program's output to learn what was compiled.
3. **A CMake project per export, run with `emcmake`.** Least code, slowest, and turned down before.

Why `columba` and not `PgCompilerBootstrap` (my reading of the author's "better suited for columba"):
the program's scripts import the runner's modules (`ecs`, `renderer`, `ui`, `input`, `window`...),
which only a VM set up by the full engine knows. `columba` compiles them as the page will.

## What gets built

### 1. The command

```
columba --export-web <out> [--no-threads] [-O0|-O1|-O2|-O3] [--width W --height H]
        [--temp <dir>] [--verbose] <main.pg | program folder>
```

- `<out>` is a folder. It is created if missing. If it exists, it must be empty or an earlier web
  export (it holds a `.columba_web` marker); otherwise the export refuses, as `--temp` does.
- The program is what `columba` would run: `resolveProgram` (a `main.pg`, or a folder with a
  `main.pg`, a `project.sz` or both).
- `-O` is the level the page compiles the scripts at; the default is the runner's.
- `--width`/`--height` (or the project's size) are the window's size before the page resizes it to
  its box.
- `--temp` and `--verbose` behave as they do for `--export`. They are refused without `--export-web`.
- Options after the program are refused with `--export-web` (on the desktop they are `args`).
- Exit 0 when `<out>` was written, 1 when it was not (with what failed), 2 for bad options.

### 2. Which scripts are compiled

Hook paths are strings `main.pg` builds while it runs, so the exporter cannot follow them. It compiles
**every `.pg` file in the program's folder**, recursively (skipping `save/`), at the chosen level, in
a VM set up as the registry sets up a hook's compiler (`ecs.setupVm`, the runner's modules, a `sys`
module with no system behind it). Compiling, not running: nothing in the program is executed. A file
that does not compile stops the export with the compiler's message, as the page would fail on it.

**One compile per file gives both its natives and its `.pgc`,** so a `.pgc` and the C++ of its natives
always come from the same typed AST and can't disagree. Each file is compiled under the path the page
will use for it (relative to the program folder: `main.pg`, `hooks/move.pg`), since a function's file
becomes its handler key.

**No stale `.pgc`.** An import takes a module's `.pgc` over its source wherever there is one. The
export copies the sources alone into a folder of its own in the temp folder and compiles there, as
Chronicle's `precompileRules` does. A `.pgc` the author's folder holds is neither read nor packed. All
files are compiled to memory first and the `.pgc` written after, so no file's compile reads another
file's fresh `.pgc` (which would carry no typed AST for its natives).

**Handler functions.** A function given as a hook (`onExecute(fun() {...})`, `onEvent("hit", hit)`)
runs as a hook program cut from its file: the file's imports, functions, classes and consts, then a
call of the handler (`buildHookProgram`). Which functions are handlers is only known at run time, so
the export compiles the hook program of every function that can be one:
- every anonymous `fun` literal, at any depth;
- every named function whose name appears other than as the callee of a call (passed, stored, returned).

A function that is only ever called is never a handler. The refusals `buildHookProgram` gives (a
function using a variable of its file) are skipped: such a function can't be a handler, and the page
gives the same refusal if it is used as one. The natives of these compiles go into `natives.sz` too.
A native typed differently in a hook program (its call sites differ) gets a second hash. The registry
holds several hashes for one name.

### 2b. What the engine needs to run a program compiled

Three engine changes, each true on the desktop too (none is a web switch):

- **The bytecode keeps where each function is written.** `ChunkSerializer` drops `ObjFunction`'s
  `sourceFile`, `sourceLine` and `sourceColumn` today, so a handler taken from a `main.pgc` is refused
  ("must be written in a .pg file compiled from source"). They are written and read with the rest of a
  function, and `BYTECODE_VERSION` goes up by one. Chronicle's shipped rules are compiled again by
  their build rule (it depends on `ChronicleRules`).
- **A script whose source is gone runs from its `.pgc`.** Asked for `x.pg` when only `x.pgc` exists,
  `ScriptRegistry::load` reads the `.pgc` without trying to compile (no error logged), and the runner
  runs `main.pg` and the project's scripts with `interpretFromBytecodeFile`. Imports already do this
  (`cparser.cpp`). When the source exists, nothing changes: it is compiled as today.
- **Precompiled handler programs.** `ScriptRegistry::loadFunction` first looks for
  `<file>.handlers/<line>_<column>.pgc` (the handler's file, its path made normal) and uses it when
  it is there; otherwise it compiles from the source as today. The compile itself moves out of
  `loadFunction` into a function the export calls too, so the page and the desktop make a hook program
  the same way. When neither exists, the error names the handler and says the export did not compile it.

### 3. The natives' C++

As in `--export`: `/tools/gen_natives.pg natives.sz natives.cpp export`. Desktop `columba` is not a
command-line PgScript host, so it runs the generator with the `PgCompilerBootstrap` of its own build
tree, whose path CMake records (my call; running the generator in an in-process VM is an equal
alternative left to the builder).

`natives.cpp` is compiled with `em++` and the web tree's flags. Its natives register themselves before
`main`, so the runner needs no list of them. Natives not in it run as bytecode in the page.

### 4. The web runner, built ahead in each web tree

In `/em` and `/em-nothreads`, a new target builds what every export links:

- **`ColumbaWebRunner`**, a static library: the runner's code (`application.cpp`, `runneroptions.cpp`)
  plus a web `main` (`/examples/Columba/webmain.cpp`, new). The web `main` takes no command line: it
  reads the program's path, level and size from a small generated source the export writes
  (`program.cpp`, see below), sets the engine root to where the engine files are packed, changes
  into the program's folder, and starts `ColumbaApp`.
- **A toolchain record** that desktop `columba` reads at export time: `em++`'s path, the compile flags,
  the include folders, the link inputs (`libColumbaWebRunner.a`, `libColumbaEngine.a`, the libraries
  they need), the link flags (the tree's `WEB_RUNTIME_LINK` and Chronicle's set), whether the tree has
  threads, and where the engine's `res/` files, `shader/` and the runner's font are. Desktop `columba`
  can't `#include` another tree's header, so the record is a file in the engine's `.sz` format
  (`<tree>/export/columba_web_toolchain.sz`), written by CMake's `file(GENERATE)`.

Desktop `columba` knows where the two trees are through two CMake cache settings of its own tree,
`COLUMBA_WEB_TREE` (default `${CMAKE_SOURCE_DIR}/em`) and `COLUMBA_WEB_NOTHREADS_TREE` (default
`${CMAKE_SOURCE_DIR}/em-nothreads`), baked into the binary. A record missing, or one whose `threads`
does not match what was asked (the `/em` tree configured without threads), refuses the export and
says which tree to build: `run make ColumbaWebRunner in /em-nothreads`.

### 5. What one export does

| Step | Output in the temp folder |
|---|---|
| copy the folder's `.pg` files alone into the stage | `stage/` |
| compile every `.pg` of the stage, collect the typed natives | `natives.sz`, each file's bytecode in memory |
| compile the hook program of every function that can be a handler | `natives.sz` (more), their bytecode |
| write the program to ship: the assets, every `.pgc`, every `<file>.handlers/` | `program/` |
| run `gen_natives.pg` (only if a native got C++) | `natives.cpp` |
| write the program's settings: path inside the page, level, size, save folder | `program.cpp` |
| compile the two sources with `em++ -MMD` | `.o`, `.d` |
| check no header the compile read is newer than the web tree's libraries | (refusal: `the engine changed since ColumbaWebRunner was built: run make ColumbaWebRunner in <tree>`) |
| link with `--preload-file` of the engine files and the program folder | `columba.js`, `columba.wasm`, `columba.data` |
| write the page from its template, with the stamp of the three files | `index.html` |
| install into `<out>` | |

**The packed file system.** Engine files at `/engine` (`res/` boot scripts, `None.png`, the runner's
font, `shader/`), the temp folder's `program/` at `/program`. It holds the program folder's files
except `*.pg`, `*.pgc`, `save/` and the export's own `<out>` and temp folder (if they are inside
it), plus the `.pgc` and `.handlers/` the export made. No source is packed.

**Installing.** Like `--export`, a failure never leaves half a folder: the new files are written beside
`<out>` and swapped in (old folder renamed aside, new one renamed in, old one removed).

**Failure.** As `--export`: the compiler's or linker's output, and the temp folder kept and named.

### 6. Saves on the web

Each tree keeps its storage (non-goal above), and the engine's mount code stays as it is (Chronicle's
live save layout depends on it). Two programs on one site must not share saves. A separate mount path
per program is not enough: IDBFS names its database after the mount path, but WasmFS's OPFS backend
roots every mounted folder at the origin's one OPFS root (`libwasmfs_opfs.js`,
`navigator.storage.getDirectory()`), so with threads every export (and a threaded Chronicle) would see
the same files.

So the web runner keeps the engine's mount (`/save`) and writes inside it, in a subfolder of its own:
`/save/<name>/`, where `<name>` is the output folder's name (my call; a `--name` option is left to the
builder if a clash shows up). It creates that subfolder itself, and points the systems' save file
there with `setSystemSaveFile` (the default is the relative `save/systems.sz`,
`/src/Engine/ECS/componentregistry.cpp:110`, which on the web would land in the unsaved
`/program/save`). The program's own `file` writes to `save/...` are the program's business, as on the
desktop. Today the desktop runner saves in `save/` beside `main.pg`; that does not change.

### 7. The page

`/examples/Columba/web/index.html.in` (new), filled in by the exporter (not CMake):

- The canvas fills the page (`100vw` / `100dvh`). In an `<iframe>` the page is the frame, so it fills
  the frame. The engine resizes the window to the canvas box, as Chronicle does.
- A "loading" line over the canvas until the program runs, and the error in its place if `main.pg`
  fails (the runner's log line).
- The canvas takes keyboard focus on click (a framed page cannot take focus on its own).
- With threads, when `crossOriginIsolated` is false, the page does what Chronicle's does
  (`/examples/Chronicle/web/index.html.in`): in a frame, it says it cannot run inside this frame and
  shows an "open in its own tab" link; in its own tab, it says the page is not cross-origin isolated and
  names the two headers (`Cross-Origin-Opener-Policy: same-origin`,
  `Cross-Origin-Embedder-Policy: require-corp`). Without threads there is no such check.
- The title is the output folder's name until the program calls `window.setTitle`.
- The three files are loaded with the stamp in their URL, as Chronicle's page does.
- No Chronicle parts (bug report, analytics).

### 8. Code shared with `--export`

A library (`PgExportCore`, native only) holds what both exporters use: `Steps`, the temp folder
(`makeTempDir`, `tempDirRefusal`, `prepareTempDir`), `commandText`, `depfileHeaders`, the stale check
on a list of libraries and headers, running a command and printing its output on failure, and the
install by rename. `PgCompilerBootstrap`'s export keeps its behaviour and its tests.

### 9. Docs

- `/examples/Columba/README.md`: a "Web" section with the command, the two trees to build first, the
  headers, the frame use, what the web leaves out.
- `/docs/compiler/EXPORT.md`: one line pointing to it.
- `/examples/Columba/TODO.md`: phase 4 updated; the unified save storage added for later.

## Constraints

- Work on `Chronicle` in this tree; parallel sessions share it (no stash, no whole-file rewrites of
  shared files; stage and commit in one command).
- The author runs builds and tests: `make <target>`, no `-j`.
- `test_compiler`, `test_aot`, `t1` and `test_chronicle` keep passing. `--export`'s behaviour and its
  tests do not change.
- ASCII-only comments. Data files in the engine's `.sz` format.
- Emscripten 5.0.2 (`/home/corse/Documents/emsdk`).

## Testing

- **Unit tests** (where `--export`'s tests live): option parsing and refusals of `--export-web`, the
  output-folder rules, reading the toolchain record, the threads mismatch refusal, the file list that is
  compiled and packed (`save/`, the sources and the author's `.pgc` left out, the export's `.pgc` in),
  the handler candidates of a file, a function's place surviving a `.pgc` round trip, the registry
  running a `.pgc` whose source is gone and a precompiled handler program.
- **The proving program:** a new small sample, `/examples/Columba/samples/natives/`, whose hook file
  holds a `native fun` the C++ writer handles and one it can't. My call: a new sample, so the boids
  sample stays comparable with its C++ twin.
- **End to end, by hand and then scripted:** export the sample with and without threads, serve `<out>`
  locally (with the two headers for the threaded one), open it in headless Chrome with playwright-core
  (the way Chronicle's web build is played), and check: the canvas draws, the console shows no
  `stale` native message, the compiled native is reported as C++ (an info line like `PG_EXPORT_INFO`'s,
  turned on by a `?info` in the page URL: my call), a save survives a reload, the `--no-threads` page works inside an `<iframe>`
  on a second page that is not isolated, and the threaded page in that frame shows the own-tab link.
- **The page compiles nothing:** the check counts the VM's compile log lines in the console and finds
  none, and a handler function's system runs.

## Left to the builder

- Exact names: `ColumbaWebRunner`, `PgExportCore`, `webmain.cpp`, `program.cpp`, the record's fields.
- Whether `gen_natives.pg` runs through `PgCompilerBootstrap` or an in-process VM.
- How `program.cpp` hands its settings to the web `main` (globals, a struct, a registration).
- The exact link flags, starting from Chronicle's set (`SAFE_HEAP` off).
- How the page's `?info` turns on the natives' info line.
- Whether the end-to-end check runs in a test target or as a script under `/examples/Columba/`.
- The size at which a packed program folder gets a warning, if any.
- The name of the precompiled handler folder (`<file>.handlers/<line>_<column>.pgc` is my call).
