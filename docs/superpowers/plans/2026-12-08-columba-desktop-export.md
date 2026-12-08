# Columba desktop export Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `columba --export <out> main.pg` writes a folder (`<name>`, `res/`, `shader/`, `program/`) that runs a Columba program on any recent Linux, its `native fun`s compiled to C++ and linked in, built with `/release`'s toolchain.

**Architecture:** The web export's code (`/examples/Columba/webexport.{h,cpp}`) becomes one exporter, `programexport`, with two targets: what differs (the record, the stamp, the marker, the link, the output's shape, `os`) is a target table; everything else is shared. `/release` builds `ColumbaDesktopRunner` (the runner as a library plus a desktop `main`) and writes `export/columba_desktop_toolchain.sz`; each export compiles `program.cpp` and `natives.cpp` with `/usr/bin/c++` and links them with the runner, the engine and its libraries, the C++ runtime, libpng and zlib statically.

**Tech Stack:** C++17, CMake 3.22, gcc (`/usr/bin/c++`), gtest (`t1`), PgScript (`gen_natives.pg`).

**Spec:** `/docs/superpowers/specs/2026-12-08-columba-desktop-export-design.md`

## Global Constraints

- Work on `Chronicle` in `/home/corse/Documents/PgEngine`; the Android session edits the same tree: no `git stash`, no whole-file rewrites of shared files, no `sed -i` with a computed line number; stage only one's own hunks (`CMakeLists.txt` above all).
- Builds `make -j4 <target>` in `/release` (the author allows it for this work; never a bare `-j`).
- No `Co-Authored-By` line. ASCII-only code comments. Data files in the engine's `.sz` format. Tools in PgScript or C++, never Python.
- `PgCompilerBootstrap --export` and `columba --export-web` keep their behaviour; their tests keep passing (`test_compiler '*Export*'`, `t1` web export tests, `examples/Columba/web/check.mjs`).
- Linux only: a `columba` built elsewhere refuses `--export` with `--export is for Linux builds for now`.
- The exported executable takes from the system only: `libc`, `libm`, the loader, `libGLX`, `libOpenGL`, `libGLdispatch`, `libX11`, `libXext`, `libxcb`, `libXau`, `libXdmcp`, `libbsd`, `libmd` (and `linux-vdso`).
- A cross-compiled tree defines no desktop export (`if(TARGET PgCompilerBootstrap AND TARGET PgExportCore)`, as for the web).

## Review Focus

1. **Double-clicked, or started from another folder.** The executable must find `res/`, `shader/` and `program/` beside itself, whatever the current directory. Test in Task 3 (`PrepareDesktopRunFindsTheProgramBesideTheExecutable`) and Task 6's run from `/tmp`.
2. **A program folder named with a space or odd characters** (`my game!`). The executable's name must be a plain file name. Test in Task 5 (`ExecutableNameOfAnOddFolder`).
3. **`--export` into a folder holding a web export, or `--export-web` into a desktop export.** Neither must overwrite the other. Test in Task 2 (`RunRefusesTheOtherTargetsFolder`).
4. **A desktop export inside the program folder** (`columba --export build/game main.pg`), exported again later. It must never be packed into the next export. Test in Task 2 (`ProgramScriptsSkipsADesktopExport`).
5. **A machine without `libpng16.a`/`libz.a`** configuring `/release`. Expected: CMake says what to install instead of an export failing at link. Pinned in Task 4's CMake (a `message(WARNING ...)` naming `libpng-dev` and `zlib1g-dev`, and no desktop record written).

---

### Task 1: `--export` on the command line

**How it's built:**
- `RunnerOptions` gains `std::string exportDesktop;` (the `<out>` of `--export`).
- `parseRunnerOptions`: `--export <out>`; refusals, each exact:
  - `--export and --export-web cannot be used together`
  - `--no-threads is an option of --export-web` (with `--export`)
  - `--temp needs --export or --export-web`, `--verbose needs --export or --export-web` (the current two lines change)
  - `--quit-after is not an option of --export`, `--no-watch is not an option of --export`, `--export takes no program arguments: <word>`
  - `--export needs a value`
- `runnerUsage()` gains `--export OUT` (`write the program as a desktop folder OUT, natives compiled to C++`); `--temp`/`--verbose` lines say `with --export or --export-web`.

**Files:** Modify `/examples/Columba/runneroptions.h`, `/examples/Columba/runneroptions.cpp`, `/test/runneroptions.cc`, `/examples/Columba/README.md` (usage block).

**Interfaces:** Produces `RunnerOptions::exportDesktop`.

- [ ] **Step 1: Red.** `/test/runneroptions.cc`: `ExportDesktopOptions` (`--export out -O2 --temp t --verbose main.pg`: `exportDesktop == "out"`, temp, verbose, O2, script), `ExportDesktopRefusals` (each refusal above, exact text, with the command line that gives it), and change `ExportWebRefusals`' two `needs --export-web` lines to the new text. `make -j4 t1`: fails to compile.
- [ ] **Step 2: Green.** `./t1 --gtest_filter='*runner_options*'` all pass.
- [ ] **Step 3: Commit** `Columba: --export on the command line`.

---

### Task 2: One exporter, two targets

![targets](figures/columba-desktop-export/targets.svg)

**How it's built:**
- `git mv` `/examples/Columba/webexport.{h,cpp}` to `programexport.{h,cpp}` and `/test/webexport.cc` to `/test/programexport.cc`; namespace `pg::webexport` becomes `pg::programexport` (every use: `main.cpp`, tests, CMake source lists of `Columba` and `t1`). A rename commit of its own, before any change of behaviour (Step 1).
- A target table, and the facts that differ go through it:

```cpp
namespace pg::programexport {
    enum class Target { Web, Desktop };

    struct TargetFacts {
        const char* record;       // "columba_web_toolchain.sz" | "columba_desktop_toolchain.sz"
        const char* stamp;        // "columba_web_built.stamp" | "columba_desktop_built.stamp"
        const char* runner;       // "ColumbaWebRunner" | "ColumbaDesktopRunner" (named in the stale message)
        const char* marker;       // ".columba_web" | ".columba_export"
        const char* tempMarker;   // ".columba_web_temp" | ".columba_export_temp"
        bool allowsOs;            // false | true
    };

    TargetFacts factsOf(Target target);
}
```

- `compileScripts(stage, scripts, level, dir, bool allowsOs = false)`: with `allowsOs`, the compile VM registers `os` (`OsModule{}`) and `importRefusal` lets `os` through.
- `staleEngineReason(libraries, stamp, headers, tree, columba, const std::string& runner = "ColumbaWebRunner")`: the message names `runner`.
- `notThePrograms` also skips a folder holding `.columba_export` or `.columba_export_temp`.
- `run(options)` dispatches on `options.exportWeb` / `options.exportDesktop`; the web path is the current one with its facts from `factsOf(Target::Web)`. The desktop path is Task 5's; until then `run` refuses `--export` with `--export is not built yet` (removed in Task 5).
- `reusableDirRefusal(out, facts.marker, flag)`: a web export's folder holds `.columba_web`, not `.columba_export`, so a desktop export into it is refused as a folder with other files, and the reverse.

**Files:** Rename as above; modify `/examples/Columba/main.cpp`, `/CMakeLists.txt` (source names only), `/test/programexport.cc`.

**Interfaces:** Produces `Target`, `TargetFacts`, `factsOf`, `compileScripts(..., bool allowsOs)`, `staleEngineReason(..., runner)`.

- [ ] **Step 1: Rename only.** `git mv` the three files, rename the namespace, update includes and CMake; `make -j4 t1 Columba`; `./t1 --gtest_filter='ProgramScripts*:StageSources*:CompileScripts*:ShippedProgram*:LinkCommand*:PageSource*:PageStamp*:Run.*:StaleEngine*:FolderPath*:PageTemplate*'` all pass as before. Commit `Columba: webexport becomes programexport` (stage only the renamed files, `main.cpp` and the CMake lines).
- [ ] **Step 2: Red.** `/test/programexport.cc`:
  - `TargetFactsOfEachTarget` (every field of both, as in the block above);
  - `CompileScriptsAllowsOsForTheDesktop` (main.pg `import "os"`: error with `allowsOs` false, none with true);
  - `ProgramScriptsSkipsADesktopExport` (`build/.columba_export` + `build/x.pg`, `old/.columba_export_temp` + `old/y.pg`: neither listed) (Review Focus 4);
  - `StaleEngineNamesItsRunner` (a header newer than the stamp, runner `ColumbaDesktopRunner`: `... run make ColumbaDesktopRunner in /release`);
  - `RunRefusesTheOtherTargetsFolder` (a folder holding `.columba_web` and `index.html` given to `--export`: exit 1, `--export <dir> has other files in it`; a folder holding `.columba_export` and `x` given to `--export-web`: exit 1, the web's line) (Review Focus 3).
  `make -j4 t1`: fails to compile.
- [ ] **Step 3: Green.** The filter of Step 1 plus the new tests pass; `node examples/Columba/web/check.mjs` on two fresh web exports of `samples/natives` (run from the scratchpad's playwright folder) prints no `FAIL`.
- [ ] **Step 4: Commit** `Columba: the exporter's two targets`.

---

### Task 3: The desktop runner and its record in `/release`

![desktop-main](figures/columba-desktop-export/desktop-main.svg)

**How it's built:**
- `/examples/Columba/desktopmain.cpp` (new): `int main(int argc, char** argv)`. Refuses on a non-Linux build (`#ifndef __linux__`: prints `this program was exported for Linux`). Calls `prepareDesktopRun(columbaWebProgram, executableDir(), cwd, args, ...)`, enters `<exe dir>/program`, makes `save/` there, runs `static ColumbaApp app(options, mainPg, executableDir(), project)` and returns `app.exec()`.
- `/examples/Columba/webprogram.{h,cpp}` gains:

```cpp
namespace pg {
    // An exported desktop program: program.mainPg / projectFile are relative to <exeDir>/program ("main.pg", ""),
    // `args` the command line's words after the executable, `cwd` the folder it was started from (launchFolder).
    // watch false, saveName "" (saves in <exeDir>/program/save). False and the reason (starting "project.sz") when
    // the project is wrong
    bool prepareDesktopRun(const WebProgram& program, const std::string& exeDir, const std::string& cwd,
                           const std::vector<std::string>& args, RunnerOptions& options, std::string& mainPg,
                           std::optional<ProjectFile>& project, std::string& error);
}
```

- CMake, in the native `Columba` block, inside the existing `if(TARGET PgCompilerBootstrap AND TARGET PgExportCore)`:
  - `add_library(ColumbaDesktopRunnerLibrary STATIC application.cpp runneroptions.cpp webprogram.cpp desktopmain.cpp osmodule.cpp process.cpp)` with `OUTPUT_NAME ColumbaDesktopRunner`, linked `PUBLIC ColumbaEngine`, include `examples/Columba`.
  - `add_custom_target(ColumbaDesktopRunner COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/export/columba_desktop_built.stamp VERBATIM)` depending on the library.
  - `add_dependencies(Columba ColumbaDesktopRunner PgCompilerBootstrap)`.
  - `find_library(COLUMBA_EXPORT_PNG libpng16.a)`, `find_library(COLUMBA_EXPORT_Z libz.a)`; either missing: `message(WARNING "columba --export needs the static libpng16.a and libz.a (apt install libpng-dev zlib1g-dev): no desktop record written")` and no record (Review Focus 5).
  - `file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/export/columba_desktop_toolchain.sz ...)` in the web record's layout (reuse `columba_sz_strings` and the genex for definitions/includes on `ColumbaDesktopRunnerLibrary`): `compiler` `${CMAKE_CXX_COMPILER}`; `compileFlags` the tree's (`CMAKE_CXX_FLAGS`, the build type's, `${CMAKE_CXX17_EXTENSION_COMPILE_OPTION}`), the runner's definitions and include folders; `linkInputs` `$<TARGET_FILE:ColumbaDesktopRunnerLibrary>`, `$<TARGET_FILE:ColumbaEngine>`, then every library `Columba` links in `/release/CMakeFiles/Columba.dir/link.txt`'s order with `libpng16.a`/`libz.a` for the `.so`; `linkFlags` `-pthread -lm -static-libstdc++ -static-libgcc`; `engineFiles` `<src>/examples/Columba/engine/res@res`, `<src>/res/None.png@res/None.png`, `<src>/res/font/Inter/static/Inter_24pt-Regular.ttf@res/font/Inter_24pt-Regular.ttf`, `<src>/res/font/Inter/OFL.txt@res/font/OFL.txt`, `<src>/shader@shader`; `threads` true.
- `readWebToolchain` gains a sibling: `bool readToolchainRecord(const std::string& tree, const std::string& file, WebToolchain& out, std::string& error);` (`readWebToolchain` calls it with `columba_web_toolchain.sz`; the missing-record message names `make ColumbaWebRunner` or `make ColumbaDesktopRunner` from the file name).

**Files:** Create `/examples/Columba/desktopmain.cpp`; modify `/examples/Columba/webprogram.{h,cpp}`, `/examples/Columba/webtoolchain.{h,cpp}`, `/CMakeLists.txt`, `/test/webprogram.cc`, `/test/webtoolchain.cc`.

**Interfaces:** Produces `prepareDesktopRun`, `readToolchainRecord`, the record and stamp files, the target `ColumbaDesktopRunner`.

- [ ] **Step 1: Red.**
  - `/test/webprogram.cc`: `PrepareDesktopRunFindsTheProgramBesideTheExecutable` (`{"main.pg", "", 3, 800, 600, ""}`, exeDir `/opt/game`, cwd `/home/u`, args `{"level2"}`: mainPg `/opt/game/program/main.pg`, `launchFolder == "/home/u"`, `programArgs == {"level2"}`, `watch == false`, `saveName == ""`, O3) (Review Focus 1); `PrepareDesktopRunReadsTheProject` (a scratch `<exe>/program/project.sz` with width 640 and `projectFile "project.sz"`: width 640, project set).
  - `/test/webtoolchain.cc`: `ReadToolchainRecordNamesItsRunner` (missing desktop record: error contains `run make ColumbaDesktopRunner in <tree>`); `ReadDesktopRecordOfThisTree` (`GTEST_SKIP` without `/release/export/columba_desktop_toolchain.sz` (path from a new define `COLUMBA_DESKTOP_TREE="${CMAKE_BINARY_DIR}"`); else: `threads`, a `linkInputs` entry ending `libpng16.a` and one ending `libz.a`, no entry ending `.so` but the system ones of Global Constraints, `-static-libstdc++` in `linkFlags`, every input exists).
  `make -j4 t1`: fails to compile.
- [ ] **Step 2: Green.** `cmake .` and `make -j4 t1 Columba` in `/release` (Columba now builds the runner and its stamp); `./t1 --gtest_filter='PrepareDesktopRun*:PrepareWebRun*:ReadToolchainRecord*:ReadDesktopRecord*:ReadWebToolchain*'` pass, none skipped.
- [ ] **Step 3: Commit** `Columba: the desktop runner and its record`.

---

### Task 4: The desktop link and the folder

**How it's built:** in `programexport.cpp`, the desktop-only pieces, each pure and tested:

```cpp
namespace pg::programexport {
    // The executable's name: the program folder's name, or the project's name for a project without main.pg;
    // every character but [A-Za-z0-9._-] made '-', none at the start; "program" when nothing is left
    std::string executableName(const std::string& folderName);

    // c++ linking the objects with the record's inputs and flags into output (the executable in the temp folder)
    std::vector<std::string> desktopLinkCommand(const WebToolchain& toolchain, const std::vector<std::filesystem::path>& objects,
                                                const std::filesystem::path& output);

    // <dir>/folder: the executable as `name`, each of engineFiles' "src@dst" copied to dst (a file or a whole folder),
    // `shipped` copied to program/, the marker .columba_export. "" or what failed
    std::string gatherDesktopFolder(const WebToolchain& toolchain, const std::filesystem::path& executable, const std::string& name,
                                    const std::filesystem::path& shipped, const std::filesystem::path& dir);

    // Copies <out>/program/save into <folder>/program/save when <out>/<name> exists (the same program); nothing
    // otherwise. "" or what failed
    std::string keepSaves(const std::filesystem::path& out, const std::string& name, const std::filesystem::path& folder);
}
```

- The engine files' `@` is split on the last `@` (a destination never holds one).
- `keepSaves` runs on the gathered folder before `installFolder`, so a failure leaves `<out>` as it was and the old saves are only removed with the old folder.

**Files:** Modify `/examples/Columba/programexport.{h,cpp}`, `/test/programexport.cc`.

**Interfaces:** Consumes `WebToolchain` (Task 3's record). Produces the four functions above.

- [ ] **Step 1: Red.** `/test/programexport.cc`:
  - `ExecutableNameOfAnOddFolder` (`"boids-native"` same; `"my game!"` gives `"my-game-"`; `".hidden"` gives `"hidden"`; `"***"` gives `"program"`) (Review Focus 2);
  - `DesktopLinkCommandLinksEverything` (`/usr/bin/c++`, the objects, every input in order, the flags, `-o <output>` last);
  - `GatherDesktopFolderLaysItOut` (a record with a file and a folder in `engineFiles`, a fake executable, a shipped folder with `main.pgc`: the folder holds `<name>` (executable bit set), `res/...`, `shader/...`, `program/main.pgc`, `.columba_export`);
  - `KeepSavesOfTheSameProgram` (out holds `game` and `program/save/systems.sz`: copied into the folder);
  - `KeepSavesNotOfAnotherProgram` (out holds `other` and `program/save/systems.sz`: nothing copied).
  `make -j4 t1`: fails to compile.
- [ ] **Step 2: Green.** The five pass.
- [ ] **Step 3: Commit** `Columba: the desktop export's link and folder`.

---

### Task 5: One desktop export

![desktop-steps](figures/columba-desktop-export/desktop-steps.svg)

**How it's built:**
- `run`'s desktop path, in the figure's order, sharing every step it can with the web path (out and temp refusals, stage, `compileScripts(..., facts.allowsOs)`, `writeShippedProgram`, `gen_natives.pg`, compile with `-MMD`, `staleEngineReason(..., facts.runner)` against `<this tree>/export/columba_desktop_built.stamp` and `columba`, `installFolder`).
- The tree is `COLUMBA_DESKTOP_TREE`. The record missing: `no desktop toolchain record ...: run make ColumbaDesktopRunner in <tree>` (Task 3's reader).
- The executable's name: `executableName(<program folder's name>)`, or `executableName(project.name)` for a project without `main.pg`.
- `program.cpp`'s `WebProgram`: `mainPg` `"main.pg"` (the main script's file name) or `""`, `projectFile` `"project.sz"` or `""`, the level, the size, `saveName ""`.
- `#ifndef __linux__`: `run` refuses `--export` with `--export is for Linux builds for now`.
- Success: `Exported <out> (desktop)`, `<n> scripts and <m> handler programs compiled`, the interpreted natives; `--verbose` lines start `export:` (Task 1 of the web plan's `Steps` prefix).
- Task 2's `--export is not built yet` refusal is removed.

**Files:** Modify `/examples/Columba/programexport.{h,cpp}`, `/test/programexport.cc`.

**Interfaces:** Consumes Tasks 2, 3, 4.

- [ ] **Step 1: Red.** `/test/programexport.cc`: `RunDesktopRefusesWithoutARecord` (`run(options, tree)` with a scratch tree holding no record: exit 1, `run make ColumbaDesktopRunner in <tree>`; the out folder not made); `RunDesktopRefusesAStaleTree` (a scratch record whose stamp is older than a header of the compile: exit 1, the `ColumbaDesktopRunner` line). Add the overload `int runDesktop(const RunnerOptions& options, const std::string& tree);` for them. `make -j4 t1`: fails to compile.
- [ ] **Step 2: Green.** The two pass; the Task 2 filter still passes.
- [ ] **Step 3: Check by hand.** `release/columba/columba --export /tmp/natives-desktop --verbose examples/Columba/samples/natives`: exit 0, each `export:` step printed, `/tmp/natives-desktop` holds `natives`, `res/`, `shader/`, `program/` (no `.pg`), `.columba_export`.
- [ ] **Step 4: Commit** `Columba: --export writes a desktop folder`.

---

### Task 6: End to end, and the docs

**How it's built:**
- Export `samples/natives` and `samples/boids-native` into `/tmp`; run each executable from `/tmp` with `timeout -s KILL 8` and read its stdout:
  - `natives`: `natives sample: started`, `native fun 'shade': C++`, `native fun 'pulse': C++`; a second run prints `natives sample: passes so far N` with N > 0; a re-export over the same folder, then a run: N still > 0 (the saves kept).
  - `boids-native`: `native fun 'flockStep': C++`.
- `ldd /tmp/natives-desktop/natives`: every line's library is in Global Constraints' list.
- Docs: `/examples/Columba/README.md` gets a "Desktop" section beside "Web": the command, the folder, what it runs on (glibc floor, GL, X11), saves kept over a re-export of the same program, `make ColumbaDesktopRunner` (built with `make Columba`), Linux only for now. `/examples/Columba/TODO.md`: the desktop export built; Windows next when wanted.

**Files:** Modify `/examples/Columba/README.md`, `/examples/Columba/TODO.md`.

- [ ] **Step 1: Run the checks above.** Expected: every line as listed. A difference is a bug of Tasks 3-5: fix it there with a test that fails first.
- [ ] **Step 2: Docs.**
- [ ] **Step 3:** `make -j4 t1 test_compiler test_aot test_chronicle` in `/release`, run all four: all pass.
- [ ] **Step 4: Commit** `Columba: desktop export checked end to end, docs`.

---

## Worked example

```
$ release/columba/columba --export ~/games/boids examples/Columba/samples/boids-native
Exported /home/corse/games/boids (desktop)
2 scripts and 3 handler programs compiled
$ ls -A ~/games/boids
.columba_export  boids-native  program  res  shader
$ cd / && ~/games/boids/boids-native | grep "native fun"
native fun 'flockStep': C++
$ ldd ~/games/boids/boids-native | awk '{print $1}'
linux-vdso.so.1 libGLX.so.0 libOpenGL.so.0 libm.so.6 libc.so.6 /lib64/ld-linux-x86-64.so.2 libGLdispatch.so.0 libX11.so.6 libxcb.so.1 libXau.so.6 libXdmcp.so.6 libbsd.so.0 libmd.so.0
```

(Expected output, written before the code; the info line carries the log's prefix on the console.)
