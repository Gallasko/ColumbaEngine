# columba as a download Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A `columba` downloaded from a GitHub Release runs programs and exports them to Linux, Windows, web with
threads and web without threads, from a Linux or a Windows host, with no compiler installed.

**Architecture:** Prebuilt runners (a desktop runner per system, a web runner per threading mode) read the program's
settings from `program/program.sz` instead of a compiled-in `columbaWebProgram`. An export compiles the bytecode as
today, then copies a runner instead of compiling and linking. The web page gets its program from a `program.pack`
that columba writes and `index.html` unpacks. A build identity hashed from the bytecode-defining sources keeps a
columba and its runners together. A new `release.yml` workflow builds, checks and drafts the Release.

**Tech Stack:** C++17, CMake, emscripten 5.0.2, MinGW-w64, GitHub Actions, zlib (already linked), gtest (`t1`).

**Spec:** `/docs/superpowers/specs/2026-12-18-columba-download-design.md`

## Global Constraints

- Work in `/home/corse/Documents/PgEngine` on the current branch (`dev`); no worktree. Other sessions share the tree:
  never `git stash`, never `git add -A`, add files by path.
- Builds: `make -j4 <target>` in `/release` (desktop), `/em`, `/em-nothreads` (web), only when the user has allowed
  this session to build; otherwise hand the user the `!`-prefixed command and wait.
- Commit messages have no `Co-Authored-By` line.
- Code comments are ASCII only (no em dashes, arrows, multiplication signs), in standard technical English and full
  sentences, matching the comment density of `/examples/Columba/programexport.cpp`.
- Data files use the engine's `.sz` serialization (`Serializer`, `defaultDeserialize`), never JSON.
- Linux executables need only glibc, GL (GLVND) and X11 from the system (`-static-libstdc++ -static-libgcc`, static
  libpng16 and zlib). Windows executables are fully static with MinGW-w64 (no DLL beside them).
- Bytecode written by a columba is read only by runners of the same build identity.
- The in-tree export path (compiled natives, `COLUMBA_WEB_EXPORT`) keeps working as today; every existing test in
  `/test/programexport.cc`, `/test/webprogram.cc`, `/test/runneroptions.cc` still passes.
- The Release is created as a **draft** on a pushed `columba-*` tag; a run started by hand uploads workflow artifacts
  only. Pushing the tag is the user's action.
- Archive names: `columba-<version>-linux-x86_64.tar.gz` and `columba-<version>-windows-x86_64.zip`, `<version>` from
  the tag (`columba-0.1` gives `0.1`).

## Review Focus

1. A program folder that holds its own `program.sz` or `program.pack`: the export must refuse with a line naming the
   file, never overwrite it silently or ship the wrong one. Test in Task 6.
2. File names with spaces, non-ASCII characters or zero bytes of content in `program.pack`: they must arrive byte for
   byte under `/program`. Test in Task 4 (C++ round trip) and the natives sample through `check.mjs` (Task 9).
3. A runners folder without the asked target (an in-tree build has no `runners/windows/`): the export must refuse
   with a line naming the target and how to get it, before writing anything. Test in Task 5.
4. A project with a `project.sz` and no `main.pg`, exported with a prebuilt runner: `program.sz` has an empty
   `mainPg` and the runner runs the project. Test in Task 2.
5. A re-export over a folder made by the compiled path (or the other way round): the same marker, so it is replaced,
   and `program/save/` is kept. Test in Task 6.

---

### Task 1: Build identity

A hash of the sources that define the bytecode, computed at build time, compiled into columba and written beside
every runner.

**Files:**
- Create: `/cmake/ColumbaBuildId.cmake` (a `cmake -P` script)
- Modify: `/CMakeLists.txt` (a custom command producing the header, a dependency of `Columba`, `t1` and the runner
  targets of Task 3)
- Test: `/test/prebuilt.cc` (new, added to `t1`'s sources next to `/test/programexport.cc`, line ~2403)

**Interfaces:**
- Produces: `<build>/generated/columba_build_id.h` defining `COLUMBA_BUILD_ID` (16 lowercase hex digits) and
  `COLUMBA_BUILD_COMMIT` (`git rev-parse --short=12 HEAD`, or `"unknown"` when git fails); the same two values in
  `<build>/generated/columba_build_id.txt`, one per line, for Task 3's runner records.

- [ ] **Step 1: Write the failing test**

```cpp
TEST(BuildId, BuildIdIsSixteenHexDigits)
{
    const std::string id = COLUMBA_BUILD_ID;
    EXPECT_EQ(id.size(), 16u);
    EXPECT_EQ(id.find_first_not_of("0123456789abcdef"), std::string::npos);
    EXPECT_FALSE(std::string(COLUMBA_BUILD_COMMIT).empty());
}
```

- [ ] **Step 2: Run it to make sure it fails**

Run: `cd /home/corse/Documents/PgEngine/release && cmake . && make -j4 t1`
Expected: compile error, `columba_build_id.h` not found.

- [ ] **Step 3: Write `/cmake/ColumbaBuildId.cmake` and its custom command**

The script takes `-DSOURCE_DIR -DOUT_DIR`, hashes with `file(SHA256)` each of these files in this order and then
`string(SHA256)` over the concatenated hashes, keeping the first 16 digits: `src/Engine/Compiler/chunk.h`,
`src/Engine/Compiler/chunk_serializer.h`, `src/Engine/Compiler/chunk_serializer.cpp`,
`src/Engine/Compiler/generated/*.inc` (sorted), `tools/vm_ops_def.pg`, `src/Engine/Compiler/tableserialization.cpp`,
`src/Engine/Compiler/ecsserialization.cpp`. It writes both outputs only when their content changes (so nothing
relinks needlessly). The custom command lists the same files as `DEPENDS`, so an uncommitted edit to any of them
changes the identity at the next build.

- [ ] **Step 4: Run the test to make sure it passes**

Run: `make -j4 t1 && ./t1 --gtest_filter='BuildId.*'`
Expected: 1 test PASSED.

- [ ] **Step 5: Commit**

```bash
git add cmake/ColumbaBuildId.cmake CMakeLists.txt test/prebuilt.cc
git commit -m "columba: a build identity hashed from the sources that define the bytecode"
```

### Task 2: The program's settings as a file

**Files:**
- Modify: `/examples/Columba/webprogram.h`, `/examples/Columba/webprogram.cpp`
- Test: `/test/webprogram.cc`

**Interfaces:**
- Produces, in `namespace pg`:

```cpp
// What a prebuilt runner runs: the same facts as WebProgram, read from program/program.sz
struct ProgramFacts
{
    std::string mainPg;        // "main.pg" (desktop) or "/program/main.pg" (web), "" for a project alone
    std::string projectFile;   // "project.sz" or "/program/project.sz", or ""
    int level = -1;
    int width = 1280, height = 720;
    std::string saveName;      // web only, "" on the desktop
    inline static std::string getType() { return "ProgramFacts"; }
};

std::string programFactsText(const ProgramFacts& facts);   // the .sz file's whole text
bool readProgramFacts(const std::string& path, ProgramFacts& out, std::string& error);
```

`readProgramFacts` fails with `error` = `"<path>: no program facts"` when the file is missing or holds no `facts`
entry. The caller builds a `WebProgram` from it with `c_str()` pointers that live as long as the `ProgramFacts`.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(ProgramFacts, ProgramFactsRoundTrip)
{
    // write programFactsText({"main.pg", "", 3, 640, 480, ""}) to a temp file, read it back:
    // mainPg "main.pg", projectFile "", level 3, width 640, height 480, saveName ""
}

TEST(ProgramFacts, ProgramFactsOfAProjectAlone)
{
    // {"", "/program/project.sz", -1, 1280, 720, "game"} round-trips with mainPg empty and saveName "game"
}

TEST(ProgramFacts, ProgramFactsRefusesAMissingFile)
{
    // readProgramFacts("<temp>/nothing.sz", ...) is false, error contains "no program facts"
}
```

- [ ] **Step 2: Run them to make sure they fail**

Run: `make -j4 t1`
Expected: compile error, `ProgramFacts` undeclared.

- [ ] **Step 3: Implement `programFactsText` and `readProgramFacts` in `/examples/Columba/webprogram.cpp`**

Read the facts the same way `readToolchainRecord` (`/examples/Columba/webtoolchain.cpp`) reads its record: a
read-only `Serializer`, the `facts` key, a `deserialize<ProgramFacts>` specialization with `defaultDeserialize`.
Write the text in the same layout as the toolchain records (`1.0.0`, then `facts: ProgramFacts { ... }`) with
`__PGSA string {...}` for strings.

- [ ] **Step 4: Run the tests to make sure they pass**

Run: `make -j4 t1 && ./t1 --gtest_filter='ProgramFacts.*:PrepareWebRun.*:PrepareDesktopRun.*'`
Expected: all PASSED.

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/webprogram.h examples/Columba/webprogram.cpp test/webprogram.cc
git commit -m "columba: the program's settings as program.sz, for runners that are not linked with them"
```

### Task 3: The prebuilt runners

The desktop and web runner mains, built a second way: settings from `program.sz`, no natives. CMake targets that
build them and lay out `runners/<target>/`.

**Files:**
- Modify: `/examples/Columba/desktopmain.cpp`, `/examples/Columba/webmain.cpp` (a `COLUMBA_PREBUILT_RUNNER` branch)
- Create: `/cmake/ColumbaRunnerRecord.cmake` (`cmake -P`: writes `runner.sz` from `columba_build_id.txt`)
- Modify: `/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1's `columba_build_id.txt`; Task 2's `readProgramFacts`.
- Produces (departures from the spec: the engine's data keeps emscripten's name `columba.data`, not `engine.data`;
  one `runner.sz` per subfolder, not one `runners/runners.sz`): a runners folder `${COLUMBA_RUNNERS_DIR}` (cache variable; default `${CMAKE_BINARY_DIR}/columba/runners`
  in a native tree, `${CMAKE_SOURCE_DIR}/release/columba/runners` in a web tree, matching how `COLUMBA_WEB_TREE`
  defaults to the user's layout) with one subfolder per runner:

```
linux/  or  windows/      columba-runner (columba-runner.exe), res/, shader/, runner.sz
web/  or  web-nothreads/  columba.js, columba.wasm, columba.data (the engine files only), index.html.in, runner.sz
```

  `runner.sz` holds `runner: RunnerRecord { target, buildId, commit, threads }` (`target` one of `linux`, `windows`,
  `web`, `web-nothreads`). One file per subfolder lets the release job gather subfolders built on different machines
  without merging a file.
- Targets: `make ColumbaRunners` (native tree: the desktop runner of the host system), `make ColumbaWebRunners` (web
  tree: the runner of the tree's threading mode).

- [ ] **Step 1: Add the `COLUMBA_PREBUILT_RUNNER` branch to both mains**

In the prebuilt build, `desktopmain.cpp` reads `<exeDir>/program/program.sz` and `webmain.cpp` reads
`/program/program.sz` with `readProgramFacts`, then builds the `WebProgram` it passes to `prepareDesktopRun` or
`prepareWebRun`. On failure: print `columba: <error>` to stderr, return 1. The compiled build stays unchanged.

- [ ] **Step 2: Add the native target `ColumbaPrebuiltDesktop` and `ColumbaRunners`**

`ColumbaPrebuiltDesktop` is built from the same sources as `ColumbaDesktopRunnerLibrary` (its main included),
`COLUMBA_PREBUILT_RUNNER` defined, output name `columba-runner`, the same static link options an export uses
(static libpng16 and zlib, `-static-libstdc++ -static-libgcc`; MinGW fully static). `ColumbaRunners` copies it, the
engine files (the same four `src@dst` pairs as `COLUMBA_WEB_ENGINE_FILES_SZ`, dst made relative) and the record
into `${COLUMBA_RUNNERS_DIR}/linux` (or `windows` under `WIN32`).

- [ ] **Step 3: Add the web target `ColumbaPrebuiltWeb` and `ColumbaWebRunners`**

`ColumbaPrebuiltWeb` is `webmain.cpp` with the web runner sources, `COLUMBA_PREBUILT_RUNNER` defined, output name
`columba`, linked with `COLUMBA_WEB_LINK_FLAGS`, the engine files preloaded at `/engine`, and
`-sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency`. `ColumbaWebRunners` copies the three files,
`/examples/Columba/web/index.html.in` and the record into `${COLUMBA_RUNNERS_DIR}/web` or `web-nothreads`.

- [ ] **Step 4: Build and check the layout**

Run: `cd /home/corse/Documents/PgEngine/release && cmake . && make -j4 ColumbaRunners && ls columba/runners/linux && cat columba/runners/linux/runner.sz && ldd columba/runners/linux/columba-runner`
Expected: `columba-runner res shader runner.sz`; the record's `buildId` equals line 1 of
`generated/columba_build_id.txt`; `ldd` lists no libstdc++, libgcc_s, libpng, libz, SDL, freetype or GLEW.

Run: `cd /home/corse/Documents/PgEngine/em-nothreads && cmake . && make -j4 ColumbaWebRunners && ls ../release/columba/runners/web-nothreads`
Expected: `columba.data columba.js columba.wasm index.html.in runner.sz`.

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/desktopmain.cpp examples/Columba/webmain.cpp cmake/ColumbaRunnerRecord.cmake CMakeLists.txt
git commit -m "columba: prebuilt desktop and web runners that read program.sz, laid out in runners/<target>/"
```

### Task 4: program.pack and the page that unpacks it

**Files:**
- Modify: `/examples/Columba/programexport.h`, `/examples/Columba/programexport.cpp`
- Modify: `/examples/Columba/web/index.html.in`
- Test: `/test/prebuilt.cc`

**Interfaces:**
- Produces, in `namespace pg::programexport`:

```cpp
// The shipped folder as one file the page unpacks under /program: "columba-pack 1\n", then one
// "<relative path>\n<size>\n" per file (sorted, '/' separators), then "\n", then every file's bytes in that order.
// "" or what failed; a path holding '\n' is refused
std::string writeProgramPack(const std::filesystem::path& shipped, const std::filesystem::path& pack);

// The reverse, into `out`: (relative path, bytes) per file. "" or what is wrong with the file
std::string readProgramPack(const std::filesystem::path& pack, std::vector<std::pair<std::string, std::string>>& out);

// pageSource gains the pack: "" for a linked page, "program.pack" for a prebuilt one
std::string pageSource(const std::string& pageTemplate, const std::string& title, const std::string& stamp, bool threads,
                       const std::string& programPack = "");

// The stamp over any number of files, in order (pageStamp's three-file form calls it)
std::string filesStamp(const std::vector<std::filesystem::path>& files);
```

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(ProgramPack, ProgramPackRoundTrip)
{
    // shipped/ holds "main.pgc" (bytes 0..255), "a b/\xc3\xa9.png" (3 bytes), "empty.txt" (0 bytes)
    // writeProgramPack then readProgramPack give exactly those three, same names, same bytes, sorted by name
}

TEST(ProgramPack, ProgramPackRefusesANewlineInAName)
{
    // a file named "bad\nname" (skip on Windows): writeProgramPack returns a line containing "bad"
}

TEST(PageSource, PageSourceFillsTheProgramPack)
{
    // a template holding "@PROGRAM_PACK@": pageSource(..., "program.pack") gives "'program.pack'",
    // the default gives "''"
}
```

- [ ] **Step 2: Run them to make sure they fail**

Run: `make -j4 t1`
Expected: compile error, `writeProgramPack` undeclared.

- [ ] **Step 3: Implement the pack, the stamp and the placeholder**

The `filesStamp` is `aot::hashOf` over the files' bytes in order, 12 hex digits, as `pageStamp` is.

- [ ] **Step 4: Teach `index.html.in` to unpack**

Add `var PROGRAM_PACK = @PROGRAM_PACK@;`. When it is not `''`, `Module.preRun` holds a function that calls
`addRunDependency('program')`, fetches `PROGRAM_PACK + STAMP` as an `ArrayBuffer`, reads the header as UTF-8 up to the
first `"\n\n"`, makes each file's folders with `FS.mkdirTree('/program/<dir>')`, writes it with `FS.writeFile`, then
calls `removeRunDependency('program')`. A failed fetch calls `stop(TITLE + ' stopped: cannot load the program')`.
The linked page (`''`) is unchanged.

- [ ] **Step 5: Run the tests to make sure they pass**

Run: `make -j4 t1 && ./t1 --gtest_filter='ProgramPack.*:PageSource.*:PageStamp.*:PageTemplate.*'`
Expected: all PASSED.

- [ ] **Step 6: Commit**

```bash
git add examples/Columba/programexport.h examples/Columba/programexport.cpp examples/Columba/web/index.html.in test/prebuilt.cc
git commit -m "columba: program.pack, the program a prebuilt page unpacks under /program"
```

### Task 5: Finding a runner, and the options that choose one

**Files:**
- Modify: `/examples/Columba/runneroptions.h`, `/examples/Columba/runneroptions.cpp`
- Modify: `/examples/Columba/programexport.h`, `/examples/Columba/programexport.cpp`
- Test: `/test/runneroptions.cc`, `/test/prebuilt.cc`

**Interfaces:**
- Consumes: Task 1's `COLUMBA_BUILD_ID`, `COLUMBA_BUILD_COMMIT`; Task 3's `runner.sz` layout.
- Produces:

```cpp
// RunnerOptions
std::string target;      // --target linux|windows, with --export; "" means the host's system
bool prebuilt = false;   // --prebuilt, with --export or --export-web

// pg::programexport
struct RunnerRecord
{
    std::string target, buildId, commit;
    bool threads = false;
    inline static std::string getType() { return "RunnerRecord"; }
};

// "linux" or "windows": the system this columba runs on
std::string hostTarget();

// The runner folder runnersDir/<target>, its record read and its build identity checked against `buildId`.
// "" or the refusal line, which names the target and what to do
std::string findRunner(const std::filesystem::path& runnersDir, const std::string& target, const std::string& buildId,
                       RunnerRecord& out);
```

Refusal lines, exactly:
- missing folder or record: `no <target> runner in <runnersDir>: download columba again, or run make ColumbaRunners (desktop) / make ColumbaWebRunners (web) in the tree`
- another identity: `the <target> runner was built from <its commit>, this columba from <COLUMBA_BUILD_COMMIT>: they do not read the same bytecode; download them together, or rebuild the runners`

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(runner_options_test, ExportTargetOptions)
{
    // "--export out --target windows main.pg": exportDesktop "out", target "windows"
    // "--export-web out --prebuilt main.pg": prebuilt true
}

TEST(runner_options_test, ExportTargetRefusals)
{
    // "--target windows main.pg" -> error "--target needs --export"
    // "--export out --target macos main.pg" -> error "--target is linux or windows"
    // "--export-web out --target linux main.pg" -> error "--target needs --export"
    // "--prebuilt main.pg" -> error "--prebuilt needs --export or --export-web"
}

TEST(FindRunner, FindRunnerReadsItsRecord)        // a record with buildId "0123456789abcdef" is found, target and threads read
TEST(FindRunner, FindRunnerRefusesAMissingTarget) // empty runnersDir: the line starts "no windows runner in"
TEST(FindRunner, FindRunnerRefusesAnotherBuild)   // buildId differs: the line contains "do not read the same bytecode"
```

- [ ] **Step 2: Run them to make sure they fail**

Run: `make -j4 t1`
Expected: compile error, `findRunner` undeclared.

- [ ] **Step 3: Implement the options, `hostTarget` and `findRunner`; add both options to `runnerUsage()`**

- [ ] **Step 4: Run the tests to make sure they pass**

Run: `make -j4 t1 && ./t1 --gtest_filter='runner_options_test.*:FindRunner.*'`
Expected: all PASSED.

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/runneroptions.h examples/Columba/runneroptions.cpp examples/Columba/programexport.h examples/Columba/programexport.cpp test/runneroptions.cc test/prebuilt.cc
git commit -m "columba: --target and --prebuilt, and the runner of a target found and checked against this build"
```

### Task 6: The prebuilt export

**Files:**
- Modify: `/examples/Columba/programexport.h`, `/examples/Columba/programexport.cpp`
- Modify: `/examples/Columba/main.cpp` (nothing else than what `run` now does, if anything)
- Test: `/test/prebuilt.cc`

**Interfaces:**
- Consumes: Tasks 2, 4, 5.
- Produces:

```cpp
// executableName gains the target's system instead of the host's #ifdef: ".exe" added when windows
std::string executableName(const std::string& folderName, bool windows);

// The export with a prebuilt runner of runnersDir: target is "linux", "windows", "web" or "web-nothreads".
// 0 written, 1 not (what failed printed), the same output lines as the compiled export
int runPrebuilt(const RunnerOptions& options, const std::string& target, const std::filesystem::path& runnersDir);
```

  `run(options)` chooses: under `COLUMBA_WEB_EXPORT`, the compiled path when `not options.prebuilt`, the target is
  the host's (desktop) and the tree's record reads; otherwise `runPrebuilt` with `<executableDir()>/runners`.
  Without `COLUMBA_WEB_EXPORT` (a release build, Task 8), always `runPrebuilt`.

`runPrebuilt` shares with `exportTo` everything up to `writeShippedProgram` (move that part into one function both
call; the reusable-folder checks, markers and `--temp` handling unchanged). Then:
- refuse when the shipped folder already holds `program.sz` (desktop and web) or `program.pack` (web), with
  `the program has its own <name>, which the export writes: rename it`;
- write `program.sz` (Task 2) into the shipped folder: desktop `mainPg` relative (`main.pg`), web absolute
  (`/program/main.pg`), `saveName` = out's folder name on the web, as `exportTo` computes them today;
- desktop: copy `runners/<target>/` without `runner.sz` into `dir/folder`, rename `columba-runner[.exe]` to
  `executableName(name, target == "windows")`, add the exec bit on a Linux target, copy the shipped program to
  `program/`, write the `.columba_export` marker, `keepSaves`;
- web: `dir/page` with the runner's `columba.js`, `columba.wasm`, `columba.data`, `writeProgramPack` to
  `program.pack`, `index.html` from the runner's `index.html.in` with `pageSource(..., filesStamp(the four files),
  threads, "program.pack")`, the `.columba_web` marker;
- the last lines: `Exported <out> (<target>, prebuilt runner)`, then for every native outcome
  `native fun '<name>' runs as bytecode (prebuilt runner)`.

- [ ] **Step 1: Write the failing tests**

Each test makes a fake runners folder with a record of `COLUMBA_BUILD_ID` and small stand-in files (the runner is
never started), and a program folder with a `main.pg` holding a `native fun`.

```cpp
TEST(RunPrebuilt, RunPrebuiltLaysOutALinuxFolder)       // out/<name> (exec bit set), out/res, out/shader, out/program/program.sz, out/program/main.pgc, out/.columba_export; no runner.sz
TEST(RunPrebuilt, RunPrebuiltNamesAWindowsExecutable)    // target "windows": out/<name>.exe
TEST(RunPrebuilt, RunPrebuiltWritesAPage)                // out/index.html has 'program.pack' and the stamp, program.pack reads back holding program.sz and main.pgc, no .pg
TEST(RunPrebuilt, RunPrebuiltWritesTheFactsOfAProjectAlone)  // a folder with project.sz only: program.sz mainPg "", projectFile "project.sz"
TEST(RunPrebuilt, RunPrebuiltRefusesTheProgramsOwnFacts) // the program folder holds program.sz: returns 1, out not created
TEST(RunPrebuilt, RunPrebuiltKeepsSavesOverACompiledExport)  // out made with the .columba_export marker and program/save/a.sz: still there after
TEST(RunPrebuilt, RunPrebuiltNamesItsNatives)            // stdout holds "native fun 'step' runs as bytecode (prebuilt runner)"
TEST(DesktopExport, ExecutableNameOfAnOddFolder)         // existing test updated to the two-argument form, both values of windows
```

- [ ] **Step 2: Run them to make sure they fail**

Run: `make -j4 t1`
Expected: compile error, `runPrebuilt` undeclared.

- [ ] **Step 3: Implement `runPrebuilt` and the choice in `run`**

- [ ] **Step 4: Run the tests to make sure they pass, the old ones too**

Run: `make -j4 t1 && ./t1 --gtest_filter='RunPrebuilt.*:DesktopExport.*:Run.*:CompileScripts.*:ShippedProgram.*'`
Expected: all PASSED.

- [ ] **Step 5: Export and run for real from the tree**

Run: `cd /home/corse/Documents/PgEngine/release && make -j4 Columba ColumbaRunners && ./columba/columba --export /tmp/natives-pre --prebuilt ../examples/Columba/samples/natives && COLUMBA_QUIT_AFTER=3 /tmp/natives-pre/natives`
Expected: the export ends with `Exported /tmp/natives-pre (linux, prebuilt runner)`; the program opens, runs 3 s,
exits 0, and its log shows `natives sample: started`.

- [ ] **Step 6: Commit**

```bash
git add examples/Columba/programexport.h examples/Columba/programexport.cpp examples/Columba/main.cpp test/prebuilt.cc test/programexport.cc
git commit -m "columba: exports with a prebuilt runner, every target from either system"
```

### Task 7: A Linux export made on Windows as a .tar.gz

**Files:**
- Create: `/examples/Columba/targz.h`, `/examples/Columba/targz.cpp` (added to `Columba`'s and `t1`'s sources)
- Modify: `/examples/Columba/programexport.cpp` (`runPrebuilt`)
- Test: `/test/prebuilt.cc`

**Interfaces:**
- Produces:

```cpp
namespace pg
{
    // folder written as a gzip'd ustar archive whose entries start with "<rootName>/": directories 0755, files 0644,
    // the file named `executable` (relative to folder) 0755, mtime 0. "" or what failed. Uses zlib's gzopen/gzwrite
    std::string writeTarGz(const std::filesystem::path& folder, const std::string& rootName, const std::filesystem::path& archive,
                           const std::string& executable);
}
```

  In `runPrebuilt`, when `hostTarget() == "windows"` and the target is `linux`, the gathered folder is written as
  `<out>.tar.gz` (root name = out's folder name) instead of installed at `<out>`; the last line says
  `Exported <out>.tar.gz (linux, prebuilt runner): unpack it on Linux`. Saves are not kept in that case (there is no
  folder to keep them from).

- [ ] **Step 1: Write the failing test**

```cpp
TEST(TarGz, TarGzKeepsTheExecutableBit)
{
    // folder: "game" (executable), "program/main.pgc", "res/a b.txt"; writeTarGz(folder, "natives", out.tar.gz, "game")
    // Linux only: `tar -tvzf out.tar.gz` (popen) lists "natives/game" with -rwxr-xr-x and the two others with -rw-r--r--;
    // unpacking it with `tar -xzf` gives the same bytes. A name over 100 bytes uses the ustar prefix field.
}
```

- [ ] **Step 2: Run it to make sure it fails**

Run: `make -j4 t1`
Expected: compile error, `writeTarGz` undeclared.

- [ ] **Step 3: Implement `writeTarGz` and its use in `runPrebuilt`**

- [ ] **Step 4: Run the test to make sure it passes**

Run: `make -j4 t1 && ./t1 --gtest_filter='TarGz.*:RunPrebuilt.*'`
Expected: all PASSED.

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/targz.h examples/Columba/targz.cpp examples/Columba/programexport.cpp CMakeLists.txt test/prebuilt.cc
git commit -m "columba: a Linux export made on Windows is a .tar.gz that keeps the executable bit"
```

### Task 8: The release build of columba and the download's layout

**Files:**
- Modify: `/CMakeLists.txt` (option `COLUMBA_RELEASE`, target `ColumbaDownload`)
- Create: `/examples/Columba/download/README.md` (the download's own short README)
- Modify: `/examples/Columba/README.md` (Desktop and Web sections, a new Download section)

**Interfaces:**
- `-DCOLUMBA_RELEASE=ON`: `Columba` is built without `COLUMBA_EXPORT_DEFINITIONS` (no tree paths, no
  `COLUMBA_WEB_EXPORT`) but still links `PgExportCore`; `run` then always takes `runPrebuilt` (Task 6).
- `make ColumbaDownload` (native tree): `${CMAKE_BINARY_DIR}/download/columba/` holding `columba[.exe]`, its `res/` and
  `shader/` (as `/release/columba/` has them), `README.md` from `/examples/Columba/download/README.md`, and
  `runners/` copied from `${COLUMBA_RUNNERS_DIR}` (whatever subfolders exist). The release job fills the missing
  runner subfolders before archiving.

- [ ] **Step 1: Add `COLUMBA_RELEASE` and `ColumbaDownload`**

- [ ] **Step 2: Write the download's README**

At most a screen: what columba is, `columba path/to/main.pg`, the four exports with one command each
(`--export OUT`, `--export OUT --target windows`, `--export-web OUT`, `--export-web OUT --no-threads`), that natives
run as bytecode in a download, that a threaded page needs COOP/COEP headers, a link to the repository's
`examples/Columba/README.md`.

- [ ] **Step 3: Build a release tree in the scratchpad and export from it**

Run: `cmake -S /home/corse/Documents/PgEngine -B <scratchpad>/rel -DCMAKE_BUILD_TYPE=Release -DCOLUMBA_RELEASE=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_HARFBUZZ=ON && cmake --build <scratchpad>/rel --target ColumbaRunners ColumbaDownload -- -j4`
then copy `/release/columba/runners/web*` into `<scratchpad>/rel/download/columba/runners/`, move the download folder
elsewhere (so no tree path can help it), and run its `columba --export /tmp/n-lin`, `--export /tmp/n-win --target windows`
(refused: no windows runner, with the Task 5 line), `--export-web /tmp/n-web --no-threads` on
`/examples/Columba/samples/natives`.
Expected: the Linux and web exports succeed; `strings columba | grep /home/corse` finds no tree path.

- [ ] **Step 4: Commit**

```bash
git add CMakeLists.txt examples/Columba/download/README.md examples/Columba/README.md
git commit -m "columba: a release build with prebuilt exports only, and the download's folder"
```

### Task 9: check.mjs for prebuilt pages

**Files:**
- Modify: `/examples/Columba/web/check.mjs`

**Interfaces:**
- `node check.mjs [--prebuilt] <threaded out> <plain out>`: with `--prebuilt`, the checks `shade runs as C++` and
  `pulse runs as C++` become `shade is not C++` / `pulse is not C++` (a prebuilt runner's registry is empty, so the
  page never prints `native fun '<name>': C++`); the sample's passes must still advance, as they are checked today.
  Every other check is unchanged.

- [ ] **Step 1: Add `--prebuilt`**

- [ ] **Step 2: Check both prebuilt pages in headless Chrome**

Run: `cd /home/corse/Documents/PgEngine/em && cmake . && make -j4 ColumbaWebRunners`, then
`/release/columba/columba --export-web /tmp/n-web --prebuilt examples/Columba/samples/natives`, the same with
`--no-threads` into `/tmp/n-web-nt`, then `node examples/Columba/web/check.mjs --prebuilt /tmp/n-web /tmp/n-web-nt`
(where `playwright-core` is installed).
Expected: every check `ok`, exit 0. Then `node examples/Columba/web/check.mjs` on two compiled exports still passes.

- [ ] **Step 3: Commit**

```bash
git add examples/Columba/web/check.mjs
git commit -m "check.mjs: --prebuilt checks pages whose natives run as bytecode"
```

### Task 10: The release workflow

**Files:**
- Create: `/.github/workflows/release.yml`

**Interfaces:**
- Triggers: `push: tags: ['columba-*']` and `workflow_dispatch`.
- Jobs, reusing the prerequisite, emsdk (5.0.2, `embuilder build sdl2 sdl2-mt zlib ogg vorbis` first) and ccache steps
  of `/.github/workflows/main.yml`:
  1. `linux` (`ubuntu-22.04`; fall back to `ubuntu-24.04` if the build fails there and say so in the commit):
     configure with `-DCOLUMBA_RELEASE=ON -DPG_UNITY_BUILD=ON` and the three `FT_DISABLE_*`, build `ColumbaRunners`
     and `ColumbaDownload`; check `ldd` of `columba` and `columba-runner` as the `columba` job of `main.yml` does;
     run every sample 3 s under xvfb; upload `download/columba` as artifact `linux-download`.
  2. `windows` (`windows-latest`, MinGW as in `main.yml`): the same configure and targets; check with `objdump -p`
     that `columba.exe` and `columba-runner.exe` import no DLL outside Windows' own (no libstdc++, libgcc, winpthread,
     SDL, png, z); upload `windows-download`.
  3. `web` (matrix `threads: [ON, OFF]`): `emcmake cmake -DWEB_THREADS=<threads> -DCOLUMBA_RUNNERS_DIR=$RUNNER_TEMP/runners`,
     build `ColumbaWebRunners`; upload `web-runner-<threads>`.
  4. `package` (needs 1-3, ubuntu): put `runners/windows/` from `windows-download` into the Linux download, and
     `runners/linux/` into the Windows one, and both web runners into both; check every `runner.sz` has the same
     `buildId`; make `columba-<version>-linux-x86_64.tar.gz` (tar, so modes stay) and
     `columba-<version>-windows-x86_64.zip`, `<version>` = the tag without `columba-`, or `dev-<short sha>` by hand;
     then, with the Linux archive unpacked in `$RUNNER_TEMP`: export `samples/natives` four ways, run the Linux one
     with `COLUMBA_QUIT_AFTER=3` under xvfb, and `check.mjs --prebuilt` the two pages; upload both archives as
     artifact `archives`.
  5. `windows-host` (needs `package`, `windows-latest`): unpack the zip, export `samples/natives` four ways, run the
     Windows export with `COLUMBA_QUIT_AFTER=3` (the image has a GL-capable desktop session; if it does not, the job
     checks the export's files and exit code only and says so in its log), upload the `.tar.gz` and two pages.
  6. `windows-host-check` (needs `windows-host`, ubuntu): unpack the Linux `.tar.gz`, check the runner's mode is
     executable, run it 3 s under xvfb, `check.mjs --prebuilt` the two pages.
  7. `publish` (needs 4 and 6, only on a tag): `gh release create <tag> --draft --title <tag>` with the two archives
     (`permissions: contents: write`).

- [ ] **Step 1: Write the workflow**

- [ ] **Step 2: Check its syntax locally**

Run: `actionlint .github/workflows/release.yml` (install it from its GitHub release into the scratchpad if missing).
Expected: no error.

- [ ] **Step 3: Commit**

```bash
git add .github/workflows/release.yml
git commit -m "ci: release workflow, columba and its runners for Linux and Windows as a draft Release"
```

- [ ] **Step 4: Hand over the first run**

The run is the user's: they push the branch and start `release.yml` by hand (artifacts only), then push a
`columba-0.1` tag when it is green. Report what to look at: the `package`, `windows-host` and `windows-host-check`
logs, and the draft Release's two archives.
