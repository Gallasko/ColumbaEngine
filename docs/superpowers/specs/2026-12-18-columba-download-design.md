# columba as a download: prebuilt runners and a release

Date: 2026-12-18. Status: draft, awaiting the user's approval.

## Intent

Anyone should be able to download `columba` from the GitHub repository, unpack it, and both run PgScript programs and
export them to every target, without building the engine and without installing a compiler. Today `columba` only
works in the tree it was built in: `--export` and `--export-web` compile and link with g++ or em++ against that
tree's libraries, through absolute paths compiled into the binary.

This design covers the first two of four projects that get there:

1. **Runner-based exports** (this design): every export target from prebuilt runners, from any host.
2. **Release packaging** (this design): CI builds columba and the runners on a tag and publishes them as a GitHub
   Release.
3. Android export: an APK shell runner, repacked and signed by columba (a later design).
4. SDK mode: compiled natives in a downloaded columba when a matching toolchain is found (a later design).

## Goals

- A downloaded `columba` runs programs on Linux x86_64 and Windows x86_64 (the user tested columba on Windows).
- From either host, `columba` exports a program to: a Linux folder, a Windows folder, a web page with threads, and a
  web page without threads.
- No compiler, emsdk or engine build is needed on the person's machine for any of these.
- The in-tree `columba` keeps exporting as today (natives compiled to C++ or wasm) when its toolchain record is there.

## Non-goals

- Android export (project 3) and compiled natives in a downloaded columba (project 4).
- macOS as a host or a target.
- An installer, a package manager entry, auto-update.
- Code-signing the Windows executables.

## Anti-goals

- A download that only works after installing g++, MinGW or emsdk: the whole point is that it does not.
- A runner and a columba from different commits being mixed silently: an export with mismatched bytecode would
  crash at the person's end, far from the cause.
- Breaking the in-tree export path the user relies on (natives compiled, `boids-native`'s wasm speedup).

## Constraints

- Bytecode written by columba must be read by a runner built from the same commit; the format is not versioned
  across commits.
- A desktop export today bakes the program's facts (`WebProgram`: main.pg, project.sz, optimization level, window
  size, save name) into `program.cpp`, compiled into the executable. A prebuilt runner cannot have them compiled in.
- A web page today gets its program through em++'s `--preload-file` at link time, into `columba.data`. A prebuilt
  page cannot be relinked.
- The Linux executables must run on any recent distribution: only glibc, GL (GLVND) and X11 from the system, as the
  desktop export already does (`-static-libstdc++`, `-static-libgcc`, static libpng and zlib).
- Windows executables are statically linked with MinGW-w64 (no DLL beside them), as the desktop export already does.
- Engine and editor data files use the engine's `.sz` serialization, not JSON.

## Approaches

Three were considered; the user picked the third (2026-12-18).

1. **Prebuilt runners, no compiler.** The download carries a finished runner per target. An export copies it and
   packs the program's bytecode and assets beside it. Works on day one, any target from any host; `native fun`s run
   as bytecode.
2. **An SDK, the person installs compilers.** The download carries the engine libraries, headers and toolchain
   records per target with relative paths; exports work as today. Natives compiled, but the person installs g++ or
   MinGW, a pinned emsdk and the NDK, the download is several hundred MB, and there are no cross-host exports.
3. **Both (picked):** approach 1 by default, approach 2 when a matching toolchain is found. Every target exports on
   day one; natives get compiled where the toolchain exists. Approach 1 is built first (this design), approach 2's
   download side is project 4. The in-tree columba is already approach 2.

The user had turned down a prebuilt desktop runner for the in-tree export (2026-12-08); that choice stands for the
in-tree path. Prebuilt runners are for the download, where no toolchain exists.

## Design

### The download

One archive per host, published on a GitHub Release:

```
columba-0.1-linux-x86_64.tar.gz        (tar keeps the executable bits)
columba-0.1-windows-x86_64.zip
```

Each unpacks to one folder:

```
columba/
  columba            (columba.exe on Windows)
  res/  shader/      the runner's engine files, as /release/columba holds today
  runners/
    runners.sz       which commit built them, which targets are present
    linux/           runner executable + res/ + shader/
    windows/         runner.exe + res/ + shader/
    web/             columba.js, columba.wasm, engine.data, index.html.in
    web-nothreads/   the same, built without threads
  README.md          short: run, export, the targets
```

Both archives carry all four runners, so either host exports to every target.

### The prebuilt desktop runner

A new build of the desktop runner main (`desktopmain.cpp`) that reads its program's facts at start from
`program/program.sz` (the `WebProgram` fields as an `.sz` file) instead of a compiled-in `columbaWebProgram`. It has
no natives: the `AotRegistry` is empty, so every `native fun` runs as bytecode. Linked like a desktop export today:
static C++ runtime, libpng and zlib on Linux; fully static with MinGW-w64 on Windows.

`columba --export OUT main.pg` with a prebuilt runner:

1. compiles every script and handler program to bytecode (the shared exporter steps, `compileScripts`,
   `writeShippedProgram`, unchanged),
2. writes `program/program.sz`,
3. copies `runners/<target>/` into `OUT/`, the executable renamed to the program's name (`executableName`, with
   `.exe` for Windows),
4. keeps `program/save/` over a re-export, as today (`keepSaves`).

### The prebuilt web runner

Built from the web runner main (`webmain.cpp`) in each web tree, with the same change: program facts from
`/program/program.sz`. The engine's files stay packed at link time into `engine.data` (they never change between
programs). The program comes in a second package that columba writes itself, with no emscripten tool:

- `program.pack`: the shipped program folder (bytecode, assets, `program.sz`) in a simple format of columba's own
  (a file list with sizes, then the bytes).
- `index.html` (from `index.html.in`) fetches `program.pack` before the runtime starts (a `Module.preRun` that adds a
  run dependency) and writes its files under `/program` with `FS.writeFile`.

The `ColumbaPlayground` web build already runs programs it did not link with, from a prebuilt wasm; the prebuilt
web runner follows the same idea with a packed program instead of the playground's editor.

`columba --export-web OUT main.pg` (and `--no-threads`) with a prebuilt runner: compile as today, write
`program.pack`, copy `columba.js`, `columba.wasm`, `engine.data` from `runners/web/` or `runners/web-nothreads/`,
fill `index.html` (`pageSource`, the stamp now over the four files). Saves, the threaded/non-threaded rules, the
refused `os` import and everything else in the README's Web section stay as they are.

### Choosing the runner

- `--export OUT` gains `--target linux|windows`, defaulting to the host's system.
- An export uses the **compiled path** (today's) when this columba has a toolchain record for the target (the
  in-tree build), and the **prebuilt path** otherwise. A cross-host target (Windows from Linux) always uses the
  prebuilt runner.
- `--prebuilt` forces the prebuilt runner even where a toolchain exists, so the in-tree columba can test exactly what
  a download does.
- The export's last lines say which path was used, and with the prebuilt path, that every `native fun` runs as
  bytecode (naming them, as the natives' report does today).

### Same-build check

`runners/runners.sz` records a **build identity**: a hash of the sources that define the bytecode (the opcode
tables, the bytecode writer and reader, the serializer), computed when the runners are built; columba compiles in
its own. An export refuses runners of another identity ("these runners do not read this columba's bytecode: download
them together", or in-tree, "run make ColumbaRunners / ColumbaWebRunners again"), and the commit is printed beside it
for the reader. A missing runner folder or target is refused with the same kind of line. *My call:* the identity is
a source hash, not the commit, so an uncommitted VM change in the tree is caught too, and an unrelated uncommitted
edit does not refuse every in-tree `--prebuilt` run.

### A Linux export made on Windows

NTFS and `.zip` cannot carry the executable bit. *My call:* when the host is Windows and the target is Linux, columba
writes `OUT.tar.gz` (the folder inside, the runner at mode 0755) in place of the folder, with a small tar and gzip
writer of its own (zlib is already linked). From a Linux host, `--target linux` and `--target windows` write folders.

### In-tree build

- `make ColumbaRunners` builds the prebuilt Linux runner into `/release/columba/runners/linux/` and writes
  `runners.sz`.
- `make ColumbaWebRunners` in `/em` and `/em-nothreads` builds the prebuilt web runners and copies them into the
  desktop tree's `columba/runners/web*/` (the tree is a cache setting, as `COLUMBA_WEB_TREE` is today).
- The Windows runner comes from a MinGW tree (CI on Windows); locally it is optional, and a missing
  `runners/windows/` only refuses `--target windows`.

### Release CI

A new workflow, `.github/workflows/release.yml`, run on a pushed tag `columba-*` (and by hand):

1. **linux job** (Ubuntu): build columba and the prebuilt Linux runner. Checks: `ldd` lists only glibc, GL and X11;
   the samples run under xvfb a few seconds.
2. **windows job** (MinGW on `windows-latest`): build columba.exe and the prebuilt Windows runner; check that neither
   needs a DLL beyond Windows' own.
3. **web jobs** (emsdk, threads and no-threads): build the two prebuilt web runners.
4. **package job**: gather the four runners and the two columba builds, write `runners.sz`, make the two archives;
   then export `samples/natives` to every target with the Linux archive's columba, run the Linux export under xvfb
   and the two web exports through `web/check.mjs` in headless Chrome (in a prebuilt mode where natives run as
   bytecode).
5. **windows-host job** (`windows-latest`): unpack the Windows archive, export `samples/natives` to all four targets,
   run the Windows export there (`COLUMBA_QUIT_AFTER`), and hand the Linux `.tar.gz` and the two pages to a Linux job
   that runs them as in step 4. *My call:* bytecode written by a MinGW columba and read by the Linux and wasm runners
   has never been tried, and "every target from either host" is a goal, so the release proves it; it costs about
   twice the check time, on a run that happens once a release.
6. **publish**: on a pushed tag, a **draft** GitHub Release with the two archives, named after the tag
   (`columba-0.1` gives `columba-0.1-linux-x86_64.tar.gz`); the user reads it and publishes it. Run by hand, the
   workflow publishes nothing and uploads the archives as workflow artifacts, to try it before tagging. *My call:* a
   draft keeps the last public step the user's.

Pushing the tag is the user's action.

## Left to the builder

- The exact `program.pack` format and its reader in `index.html`, as long as columba writes it with no emscripten
  tool.
- Field names in `program.sz` and `runners.sz`.
- Which Ubuntu image the Linux job builds on: an older one (22.04) widens the glibc range, if the build works there.
- How the export copies a runner (a whole-folder copy is fine).
- The release columba is built without the in-tree export paths baked in (`COLUMBA_WEB_EXPORT`, tree paths,
  `PgCompilerBootstrap`) but with the prebuilt path; how the build switches between the two is the builder's.
- The archive version comes from the tag, not the project's CMake version.
- Sharing code between `desktopmain.cpp` / `webmain.cpp` and their prebuilt variants (one main with a compile-time
  switch, or two mains).
- README updates for the Desktop and Web sections and the download's own README.
