# Columba web export Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `columba --export-web <out> main.pg` writes a folder (`index.html`, `columba.js`, `columba.wasm`, `columba.data`) that runs a Columba program in a browser, its `native fun`s compiled to wasm and linked with the runner.

**Architecture:** The platform-neutral parts of `PgCompilerBootstrap --export` move into a library, `PgExportCore`, that both exporters link. Each web build tree (`/em` with threads, `/em-nothreads`) builds the runner as a library, `ColumbaWebRunner`, and writes a toolchain record (`.sz`). Desktop `columba` compiles every script of the program in a headless VM. That one compile gives each file's natives and its `.pgc`. It also compiles a hook program for every function that can be a handler. `/tools/gen_natives.pg` writes the natives' C++, then that tree's `em++` compiles and links them, and the export packs the program's assets with the bytecode only: no source ships. The engine learns to run a `.pgc` whose source is gone, and to load a precompiled handler program.

**Tech Stack:** C++17, CMake, Emscripten 5.0.2 (`/home/corse/Documents/emsdk`), gtest (`t1`, `test_compiler`), PgScript (`gen_natives.pg`), playwright-core for the end-to-end check.

**Spec:** `/docs/superpowers/specs/2026-12-08-columba-web-export-design.md`

## Global Constraints

- Work on `Chronicle` in `/home/corse/Documents/PgEngine`; parallel sessions share the tree: no `git stash`, no whole-file rewrites of shared files, stage and commit in one command (`git add a b && git commit -m ...`).
- The author runs builds and tests: give `make <target>` (no `-j`) in `/release`, `/em`, `/em-nothreads` and wait for the result.
- No `Co-Authored-By` line in commits.
- ASCII-only code comments (no em dashes, arrows, `x` signs).
- Data files in the engine's `.sz` format, never JSON or YAML.
- Tools in PgScript or C++, never Python.
- `test_compiler`, `test_aot`, `t1` and `test_chronicle` keep passing. `--export`'s behaviour and its tests do not change.
- The engine's save mount code (`/src/Engine/engine.cpp:434-472`) is not changed: Chronicle's live saves depend on it.
- Threads by default; `--no-threads` uses `/em-nothreads`. A threaded export is a page of its own; an export for an article's `<iframe>` is made with `--no-threads`.
- Saves of an exported program go in `/save/<name>/` inside the engine's mount, `<name>` the output folder's name.

## Review Focus

1. **A native written in `main.pg` and used by a function handler.** The handler's hook program is `main.pg` again, reduced; if the typed AST differs there, its hash differs and the native silently runs as bytecode. Expected: C++ in the page, both hashes in `natives.sz`. Test in Task 5 (`CompileScriptsKeepsTheNativesOfHandlerPrograms`), pinned in the page by the sample's handler in Task 8.
2. **A program that imports `os`.** It compiles on the desktop but the page has no `os`. Expected: the export refuses and names the file and the module. Test in Task 5.
3. **`<out>` or `--temp` inside the program folder** (`columba --export-web web main.pg` from the program folder). Expected: neither is compiled nor packed, and a second export does not pack the first. Test in Task 5.
4. **A handler declared in a module that a hook imports as `../lib`.** The function's file is then `hooks/../lib.pg`, so a lookup by that text misses `lib.pg.handlers/`, and with no source in the page the handler fails. Expected: the registry and the export both use the normal path (`lib.pg`). Tests in Task 2 (`PrecompiledHandlerFoundThroughADotDotPath`) and Task 5.
5. **A `--temp` or program path with a space or an `@`.** The shipped folder is under the temp folder, and `--preload-file src@dst` splits on `@`; Emscripten escapes it as `@@`. Expected: the export works. Test in Task 6.

---

### Task 1: PgExportCore, the code both exporters share

![shared](figures/columba-web-export/shared.svg)

**How it's built:**
- `/src/Engine/Export/exportcore.h` and `exportcore.cpp` (new), namespace `pg::exporter`: what moves out of `/examples/PgCompiler/export.cpp` with its body as it is, plus two new functions.
- `export.h` keeps `Request`, `payloadSource`, `compileCommand`, `linkCommand`, `staleReason(headers)`, `exportProgram`, and includes `Export/exportcore.h`, so `/test/pgcompiler/unit/test_export.cc` compiles unchanged.
- CMake: `add_library(PgExportCore STATIC src/Engine/Export/exportcore.cpp)` in the native-only block, include dir `src/Engine`. It does not contain `process.cpp`: `PgCompilerBootstrap` and `test_compiler` link it before `PgScriptHost` (which has `process.cpp`); `Columba` and `t1` compile `process.cpp` themselves.

**Files:**
- Create: `/src/Engine/Export/exportcore.h`, `/src/Engine/Export/exportcore.cpp`
- Modify: `/examples/PgCompiler/export.h`, `/examples/PgCompiler/export.cpp`, `/CMakeLists.txt` (native block near line 583; `test_compiler` near line 2200)
- Test: `/test/pgcompiler/unit/test_export.cc`

**Interfaces:**
- Produces (all in `pg::exporter`):

```cpp
class Steps;                                                     // moved as is
std::string commandText(const std::vector<std::string>& command); // moved as is
std::vector<std::filesystem::path> depfileHeaders(const std::string& text); // moved as is
std::filesystem::path makeTempDir(const std::string& prefix = "pg_export_");

// "" when dir is missing, empty, or holds `marker`; otherwise why not, naming `flag` ("--temp", "--export-web")
std::string reusableDirRefusal(const std::filesystem::path& dir, const std::string& marker, const std::string& flag);
// Creates dir, removes each of `files` from it, writes `marker` holding `note`. Throws filesystem_error
void prepareReusableDir(const std::filesystem::path& dir, const std::vector<std::string>& files,
                        const std::string& marker, const std::string& note);

// "" when exe is newer than every lib and every header is older than the newest lib; otherwise `message`
std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                        const std::vector<std::filesystem::path>& headers, const std::string& message);

// Runs command (process::run); on a non-zero exit prints its out and err, then gives "<what> exited with <code>"
std::string runStep(const std::vector<std::string>& command, const std::string& what);

// file copied beside `out` and renamed over it (the current install of --export)
std::string installFile(const std::filesystem::path& built, const std::filesystem::path& out);
// folder `built` copied to <out>.pg_export_tmp, <out> renamed to <out>.pg_export_old, the copy renamed to <out>,
// the old one removed. On any failure <out> is as it was. "" or what failed
std::string installFolder(const std::filesystem::path& built, const std::filesystem::path& out);
```

- `tempDirRefusal(dir)` and `prepareTempDir(dir)` stay in `export.h` as one-line wrappers (marker `.pg_export`, flag `--temp`, the current file list); the three-argument `staleReason(exe, libs, headers)` stays too, passing the current PgCompilerBootstrap message.

- [ ] **Step 1: Red.** In `test_export.cc`, add `InstallFolderReplacesAnEarlierExport` (out holds `a.txt`; built holds `b.txt`; after: out has `b.txt` only, no `<out>.pg_export_tmp` or `.pg_export_old` left), `InstallFolderIntoANewPath` (out missing: created with built's files), `ReusableDirRefusalNamesItsFlag` (a folder with `x.txt` and no marker: the message starts with `--export-web <dir> has other files in it`), `StaleReasonGivesItsMessage` (a lib newer than exe: returns exactly the message passed). Run `make test_compiler` (author) then `./test_compiler --gtest_filter='*InstallFolder*:*ReusableDir*:*StaleReasonGives*'`: fails to compile (functions missing).
- [ ] **Step 2: Green.** Move the code, add `installFolder`, `reusableDirRefusal`, `prepareReusableDir`, `runStep`, the CMake library and links. `./test_compiler --gtest_filter='*Export*'` all pass (the 37 existing export tests and the 4 new ones).
- [ ] **Step 3: Commit** `Export: PgExportCore, the parts of --export no platform owns`.

---

### Task 2: The engine runs a program from its bytecode

![compiled-run](figures/columba-web-export/compiled-run.svg)

**How it's built:**
- **Function places in the bytecode.** `ChunkSerializer::serializeFunctionImpl`/`deserializeFunctionImpl` (`/src/Engine/Compiler/chunk_serializer.cpp:274`) write and read `ObjFunction::sourceFile` (a string, as the name is written), `sourceLine` and `sourceColumn` (int32) after the function's name. `BYTECODE_VERSION` (`chunk_serializer.h:18`) becomes `2`. A `.pgc` of version 1 is refused with the existing version error. On the desktop the hook registry compiles the source again, and an import of a stale module names the file.
- **A source gone, its `.pgc` there.** In `ScriptRegistry::load` (`/src/Engine/ECS/scriptregistry.cpp:46`): a `.pg` path whose file does not exist but whose `.pgc` does is loaded like a `.pgc` path (`compileOnLoad = false`, no compile, no error line), with a `LOG_MILE` `Loading precompiled script: <path>c (no source)`. In `ColumbaApp`'s entry loop (`/examples/Columba/application.cpp:147`): a script whose file does not exist but whose `.pgc` does runs with `interpretFromBytecodeFile(script + "c")`.
- **The hook program compile, shared.** The compile in `ScriptRegistry::loadFunction` (lines 143-180, from `setupVm` to `compileToBytecode`) moves into a free function in `/src/Engine/ECS/functionhook.{h,cpp}`. `loadFunction` calls it, and so does the export (Task 5).
- **Precompiled handler programs.** `loadFunction` first reads `precompiledHandlerPath(ref)`. When the file is there, its bytes are the handle's code, and no source is read. Otherwise it goes on as today. When both are missing, the error is `the handler function at <key> has no hook program: the export did not compile it, and <file> is not here to compile it from`.
- **Handler candidates.** `handlerCandidates` in `functionhook.cpp` uses the file's `walkStatement`/`walkExpression`. It collects every `AnonymousFunction` (its `token`) and every `FunctionStatement` (its `name` token) whose name is read anywhere other than as the callee of a call: a `VarExpression`/identifier of that name not directly under a call's callee slot. The positions match what `buildHookProgram`'s `at()` compares.

**Files:**
- Modify: `/src/Engine/Compiler/chunk_serializer.h`, `/src/Engine/Compiler/chunk_serializer.cpp`, `/src/Engine/ECS/scriptregistry.cpp`, `/src/Engine/ECS/functionhook.h`, `/src/Engine/ECS/functionhook.cpp`, `/examples/Columba/application.cpp`
- Test: `/test/pgcompiler/unit/test_cross_script.cc` (`test_compiler`), `/test/scriptregistry.cc`, `/test/functionhook.cc` (`t1`)

**Interfaces:**
- Produces (namespace `pg`, in `functionhook.h`):

```cpp
// The hook program of `ref` from `source` (the declaring file's text), compiled as loadFunction compiled it:
// ecs->setupVm, a `sys` module for sysCtx (nullptr: a module with no system, for a compile only), the
// file's imports found from ref.program's folder. "" and the bytes, or why not (buildHookProgram's refusal)
std::string compileHandlerProgram(EntitySystem* ecs, const FunctionHookRef& ref, const std::string& source,
                                  StandardSystemImpl* sysCtx, std::vector<char>& out);

// Every function of the file that can be given as a handler: each anonymous fun, each named function used
// other than as a callee. ref.file = file, ref.program = program, line/column/name from the token
std::vector<FunctionHookRef> handlerCandidates(const std::queue<StatementPtr>& statements,
                                               const std::string& file, const std::string& program);

// "<normal file>.handlers/<line>_<column>.pgc": ref.file made lexically normal ("hooks/../lib.pg" -> "lib.pg")
std::string precompiledHandlerPath(const FunctionHookRef& ref);
```

- [ ] **Step 1: Red.** In `t1`:
  - `test_cross_script.cc` (in `test_compiler`): `PgcKeepsWhereAFunctionIsWritten` (compile a two-function source as `a.pg` to bytes, read them back: each `ObjFunction` has `sourceFile == "a.pg"` and the line and column the source gives), `PgcOfAnOldVersionIsRefused` (version field 1: deserialize fails).
  - `scriptregistry.cc`: `LoadRunsAPgcWhoseSourceIsGone` (compile `h.pg` to `h.pgc`, delete `h.pg`, `load("h.pg")`: handle has code, no `Failed to compile` in the log), `LoadStillCompilesAPresentSource` (an edited `h.pg` beside an old `h.pgc`: the new code is the one run).
  - `functionhook.cc`:
    - `HandlerCandidatesOfAFile`: a file with `fun helper()` only called, `fun hit()` passed to `onEvent`, `var f = fun() {}`, and a nested `fun() {}` inside a call argument. Expected: hit and the two anonymous ones, with the positions `functionHookRef` would give for them at run time.
    - `CompileHandlerProgramMatchesLoadFunction`: the same bytes as the compile `loadFunction` does today.
    - `PrecompiledHandlerIsUsed`: a `main.pg.handlers/3_5.pgc` and no `main.pg`. `loadFunction` succeeds and reads no source.
    - `PrecompiledHandlerFoundThroughADotDotPath`: ref.file `hooks/../lib.pg` finds `lib.pg.handlers/...`.
    - `HandlerWithNeitherNamesTheExport`: the error text above.
  - The author runs `make t1 test_compiler`, then `./test_compiler --gtest_filter='*Pgc*'` and `./t1 --gtest_filter='Load*Pgc*:LoadStill*:*Handler*'`: fail to compile.
- [ ] **Step 2: Green.** Implement. Both filters pass; `./t1 --gtest_filter='*FunctionHook*:*ScriptRegistry*'` and `./test_compiler` still pass. On the desktop, `release/columba/columba examples/Columba/samples/inline/main.pg --quit-after 2` runs as before.
- [ ] **Step 3:** The author runs `make test_chronicle` (its shipped rules are compiled again at version 2) and `./test_chronicle`: passes.
- [ ] **Step 4: Commit** `Engine: a program runs from its bytecode, handler programs precompiled`.

---

### Task 3: The web main and the save folder

![web-main](figures/columba-web-export/web-main.svg)

**How it's built:**
- `/examples/Columba/webprogram.h`, `.cpp` (new): the struct a generated `program.cpp` defines, and a pure function that turns it into what `ColumbaApp` takes. Compiled into `t1` and into `ColumbaWebRunner`.
- `/examples/Columba/webmain.cpp` (new, web only): `int main(int argc, char** argv)` calls `prepareWebRun(columbaWebProgram, ...)`, `setEngineRoot("/engine")`, `chdir("/program")`, creates `/save/<name>` (`mkdir`, ignore EEXIST), runs `ColumbaApp`. `--info` in argv (from the page's `?info`, Task 7) sets the logger to show INFO lines of the domain `Typed natives` (`/src/Engine/Compiler/aot/registry.cpp:94` already logs `native fun 'f': C++` there).
- `RunnerOptions` gains `std::string saveName;` (empty on the desktop). `configFor` sets `config.saveSystemFile = saveName + "/system.sz"` when it is set; the setup function calls `ecs.getComponentRegistry()->setSystemSaveFile("/" + config.saveFolder + "/" + saveName + "/systems.sz")`. The desktop path is unchanged.

**Files:**
- Create: `/examples/Columba/webprogram.h`, `/examples/Columba/webprogram.cpp`, `/examples/Columba/webmain.cpp`
- Modify: `/examples/Columba/runneroptions.h`, `/examples/Columba/application.cpp`, `/CMakeLists.txt` (`t1` sources)
- Test: `/test/webprogram.cc` (new, in `t1`)

**Interfaces:**
- Produces:

```cpp
namespace pg {
    // Written by columba --export-web into program.cpp: what the page runs
    struct WebProgram {
        const char* mainPg;       // "/program/main.pg", or "" when a project.sz runs alone
        const char* projectFile;  // "/program/project.sz", or ""
        int level;                // a VmOptimizationLevel, or -1 for the runner's default
        int width, height;        // the window before the page resizes it
        const char* saveName;     // the output folder's name: saves in /save/<saveName>/
    };

    // Defined by the generated program.cpp, read by webmain.cpp
    extern const WebProgram columbaWebProgram;

    // options (size, level, saveName, watch false, launchFolder "/program"), mainPg and projectPath as the
    // desktop's resolveProgram gives them; a project.sz is read here as main.cpp reads it. False and the
    // reason in error when the project is wrong
    bool prepareWebRun(const WebProgram& program, RunnerOptions& options, std::string& mainPg,
                       std::optional<ProjectFile>& project, std::string& error);
}
```

- [ ] **Step 1: Red.** `/test/webprogram.cc`: `PrepareWebRunKeepsTheExportedSettings` (`{"/x/main.pg", "", 2, 800, 600, "boids"}`: width 800, height 600, `*options.level == VmOptimizationLevel::O2`, saveName `boids`, `watch == false`, `launchFolder == "/program"`, mainPg `/x/main.pg`), `PrepareWebRunDefaultLevel` (level -1: `options.level` empty), `PrepareWebRunReadsTheProject` (a scratch `project.sz` with width 640: options.width 640, project set), `PrepareWebRunRefusesABrokenProject` (false, error starts with `project.sz`). `make t1`, then `./t1 --gtest_filter='PrepareWebRun*'`: fails to compile.
- [ ] **Step 2: Green.** Write the files; `./t1 --gtest_filter='PrepareWebRun*:RunnerOptions*'` passes. `release/columba/columba examples/Columba/samples/boids/main.pg --quit-after 2` still saves to `examples/Columba/samples/boids/save/` (desktop unchanged).
- [ ] **Step 3: Commit** `Columba: the web main and its save folder`.

---

### Task 4: ColumbaWebRunner and the toolchain record in each web tree

**How it's built:**
- In the Emscripten branch of `/CMakeLists.txt`: `add_library(ColumbaWebRunner STATIC examples/Columba/application.cpp examples/Columba/runneroptions.cpp examples/Columba/webprogram.cpp examples/Columba/webmain.cpp)`, include `examples/Columba`, linked to `ColumbaEngine`. Its compile flags are the tree's.
- The same branch writes `${CMAKE_BINARY_DIR}/export/columba_web_toolchain.sz` with `file(GENERATE)`, in the format `readWebToolchain` reads (see `/examples/Columba/samples/project/project.sz` for the layout: `1.0.0`, then `toolchain: WebToolchain { ... }`).
- Link flags recorded: the tree's `CMAKE_EXE_LINKER_FLAGS`, `WEB_RUNTIME_LINK`, `-s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -sSTACK_SIZE=1048576 -sDEFAULT_PTHREAD_STACK_SIZE=1048576`, `USE_FLAGS`, as Chronicle's target has them (`/CMakeLists.txt` near line 1370); no `SAFE_HEAP`.
- Engine files recorded as `--preload-file` pairs: `examples/Columba/engine/res@/engine/res`, `res/None.png@/engine/res/None.png`, `res/font/Inter/static/Inter_24pt-Regular.ttf@/engine/res/font/Inter_24pt-Regular.ttf`, `shader@/engine/shader` (absolute source paths).
- In the native tree: two cache settings, `COLUMBA_WEB_TREE` (default `${CMAKE_SOURCE_DIR}/em`) and `COLUMBA_WEB_NOTHREADS_TREE` (default `${CMAKE_SOURCE_DIR}/em-nothreads`), and the path of this tree's `PgCompilerBootstrap` and of `/tools/gen_natives.pg`, given to `Columba` and `t1` as compile definitions `COLUMBA_WEB_TREE`, `COLUMBA_WEB_NOTHREADS_TREE`, `COLUMBA_BOOTSTRAP`, `COLUMBA_GEN_NATIVES`.
- `/examples/Columba/webtoolchain.h`, `.cpp` (new, desktop): the struct and its reader.

**Files:**
- Create: `/examples/Columba/webtoolchain.h`, `/examples/Columba/webtoolchain.cpp`, `/test/webtoolchain.cc`, `/test/fixtures/columba_web_toolchain.sz` (or under `/testdeps/`, copied beside `t1`)
- Modify: `/CMakeLists.txt` (Emscripten branch near line 124; `Columba` near line 1705; `t1` sources)

**Interfaces:**
- Produces:

```cpp
namespace pg {
    struct WebToolchain {
        std::string tree;                       // the web build folder
        std::string compiler;                   // em++
        std::vector<std::string> compileFlags;  // flags, -D and -I, as the tree compiles ColumbaWebRunner
        std::vector<std::string> linkInputs;    // libColumbaWebRunner.a, libColumbaEngine.a
        std::vector<std::string> linkFlags;
        std::vector<std::string> engineFiles;   // "src@dst" for --preload-file
        bool threads = true;
        inline static std::string getType() { return "WebToolchain"; }
    };

    // <tree>/export/columba_web_toolchain.sz. False and a one-line reason (naming the file and
    // "run make ColumbaWebRunner in <tree>" when it is missing)
    bool readWebToolchain(const std::string& tree, WebToolchain& out, std::string& error);
}
```

- [ ] **Step 1: Red.** `/test/webtoolchain.cc`: `ReadWebToolchainReadsEveryField` (the fixture: compiler, two compile flags, two inputs, `threads == false`, one engine file), `ReadWebToolchainMissingTellsWhatToBuild` (a scratch tree with no record: error contains `run make ColumbaWebRunner in <tree>`), `ReadWebToolchainOfTheRealTrees` (for each of `COLUMBA_WEB_TREE`, `COLUMBA_WEB_NOTHREADS_TREE`: `GTEST_SKIP()` when the record is missing, else it reads and `threads` is true for the first, false for the second). `./t1 --gtest_filter='ReadWebToolchain*'`: fails to compile.
- [ ] **Step 2: Green.** Reader, CMake. The author runs `cmake .` and `make ColumbaWebRunner` in `/em` and in `/em-nothreads`, then `make t1` in `/release`. `./t1 --gtest_filter='ReadWebToolchain*'`: 3 pass, none skipped.
- [ ] **Step 3: Commit** `Columba: the web runner library and its toolchain record`.

---

### Task 5: `--export-web` options, and the scripts compiled

![compile](figures/columba-web-export/compile.svg)

**How it's built:**
- `RunnerOptions` gains `exportWeb` (the `<out>` path, empty when not exporting), `noThreads`, `tempDir`, `verbose`. `parseRunnerOptions` refuses (exit 2, one line): `--no-threads`, `--temp`, `--verbose` without `--export-web`; `--export-web` without a folder; `--quit-after` or `--no-watch` with it; words after the program with it (`--export-web takes no program arguments: <word>`).
- `/examples/Columba/webexport.h`, `.cpp` (new): the list of scripts, the stage, and their compile.
  - **The compile VM:** a headless `EntitySystem` with a `ThemeSystem`; `ecs.setupVm(vm)`; `registerScriptModules(&ecs, &vm, nullptr, nullptr, sink, &requests)` (null renderer and input: a module's functions are only called at run time); the `ui` / `texture` modules as `ColumbaApp` gets them; and `sys` as `SystemModule{nullptr}`, as the registry compiles a hook. No `os` module. The level is set on `ecs` before `setupVm`.
  - **One compile per file:** `Lexer` + `vm.compileToBytecode(tokens, bytes)`, nothing run. `vm.currentFileName` is the path relative to the stage (`hooks/a.pg`), and the current folder is the stage for the whole compile (a scoped `chdir`, restored on every exit). That makes each function's `sourceFile` the path the page uses.
  - **Handler candidates:** `vm.astTransform` gathers them with `handlerCandidates(statements, file, "main.pg")` (Task 2) and returns true, without changing the statements. Each candidate then goes through `compileHandlerProgram(&ecs, ref, source, nullptr, bytes)`. A refusal is skipped, with a `Steps` line under `--verbose`.
- **The stage:** `stageSources` copies the `.pg` files of `programScripts` into `<dir>/stage/`, keeping their paths. Nothing else is copied: no `.pgc` from the author's folder is ever read.
- **Everything to memory first:** bytecode is held in memory and written into `<dir>/program/` only when every compile has succeeded, so a later file never imports an earlier file's fresh `.pgc`.
- `os` imported: the compile fails with `not found as file or native module`. The export turns that into `<file>: imports os, which a web page does not have`.
- **An import outside the folder** (`../shared/lib`): not in the stage, so the compile fails. The export turns that into `<file>: imports <path>, outside the program's folder: a web page has only the folder`.
- **Outcomes** are kept once per (name, hash, file). `vm.typedNatives` of every compile, handler programs included, goes into one `natives.sz` with `aot::typedNativesFile`, which writes one (name, hash) once. Two hashes for one name are both written. Check that `gen_natives.pg` gives them distinct C++ symbols; if it doesn't, fix it there (`/tools/gen_natives.pg`) in this task.

**Files:**
- Create: `/examples/Columba/webexport.h`, `/examples/Columba/webexport.cpp`, `/test/webexport.cc`
- Modify: `/examples/Columba/runneroptions.h`, `/examples/Columba/runneroptions.cpp`, `/test/runneroptions.cc`, `/CMakeLists.txt` (`Columba` and `t1` sources: `webexport.cpp`, `webtoolchain.cpp`; `t1` gets `src/Engine/Helpers/process.cpp` and links `PgExportCore`)

**Interfaces:**
- Consumes: `RunnerOptions` (Task 3), `PgExportCore` (Task 1), `compileHandlerProgram`, `handlerCandidates`, `precompiledHandlerPath` (Task 2).
- Produces:

```cpp
namespace pg::webexport {
    // Every .pg under folder, sorted, recursively; not under folder/save, `out` or `temp` (either may be empty)
    std::vector<std::filesystem::path> programScripts(const std::filesystem::path& folder,
                                                      const std::filesystem::path& out, const std::filesystem::path& temp);

    // Copies the scripts (paths relative to folder) into stage, paths kept, and nothing else
    std::string stageSources(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& scripts,
                             const std::filesystem::path& stage);

    struct CompiledProgram {
        std::vector<NativeOutcome> outcomes;                      // once per (name, hash, file)
        std::vector<std::pair<std::string, std::vector<char>>> files;     // "hooks/a.pgc" -> bytes
        std::vector<std::pair<std::string, std::vector<char>>> handlers;  // precompiledHandlerPath -> bytes
        std::string error;                                        // "" when every script compiled
    };

    // Compiles every .pg of the stage (and each handler candidate's hook program) in a VM set up as a hook's,
    // with the stage as the current folder; writes natives.sz into dir. Writes nothing into the stage
    CompiledProgram compileScripts(const std::filesystem::path& stage, const std::vector<std::filesystem::path>& scripts,
                                   VmOptimizationLevel level, const std::filesystem::path& dir);
}
```

- [ ] **Step 1: Red.** `/test/runneroptions.cc`: `ExportWebOptions` (`--export-web out --no-threads -O2 --temp t --verbose main.pg`: every field set), `ExportWebRefusals` (each refusal above, exact first words). `/test/webexport.cc`, on scratch folders:
  - `ProgramScriptsSkipsSaveOutAndTemp` (main.pg, hooks/a.pg, save/x.pg, web/y.pg as out, build/z.pg as temp, lib.pgc: gives main.pg and hooks/a.pg);
  - `CompileScriptsCollectsNativesOfEveryFile` (main.pg with `native fun f(a: int) -> int`, hooks/h.pg with one, both importing `lib.pg` with one: 3 outcomes, compiled, natives.sz holds 3 natives);
  - `CompileScriptsKnowsTheRunnersModules` (a script importing ecs, renderer, input, window, theme, ui, texture, log, math, file, json: no error);
  - `CompileScriptsRefusesOs` (error is `<path>: imports os, which a web page does not have`);
  - `CompileScriptsStopsOnACompileError` (error names the file and the compiler's line);
  - `StageSourcesCopiesTheSourcesOnly` (folder with main.pg, hooks/a.pg, lib.pgc, img.png: the stage has main.pg and hooks/a.pg);
  - `CompileScriptsIgnoresTheFoldersPgc` (a `lib.pgc` from another `lib` in the author's folder: the outcomes hold lib.pg's own native, and `files` has a `lib.pgc` made from lib.pg's source);
  - `CompileScriptsMakesEveryPgc` (`files` names main.pgc, hooks/a.pgc and lib.pgc; each read back with `ChunkSerializer` runs; a function in main.pgc has `sourceFile == "main.pg"`);
  - `CompileScriptsMakesHandlerPrograms` (main.pg giving `onExecute(fun() {...})` and `onEvent("e", hit)`, plus a helper only called: two entries in `handlers`, at `main.pg.handlers/<line>_<column>.pgc`);
  - `CompileScriptsSkipsARefusedHandler` (an anonymous function using a top-level `var` of main.pg: no handler entry, no error);
  - `CompileScriptsKeepsTheNativesOfHandlerPrograms` (main.pg's `native fun pulse` used by a handler: natives.sz holds pulse under every hash the compiles gave, and an outcome for it);
  - `CompileScriptsRefusesAnImportOutsideTheFolder` (main.pg imports `../shared/lib`: the error above);
  - `CompileScriptsNormalizesAModulesHandlerPath` (hooks/a.pg imports `../lib`, and lib.pg declares a handler: its entry is `lib.pg.handlers/...`, Review Focus 4);
  - `CompileScriptsWritesNothingInTheStageOrTheFolder` (both file lists are the same after; the current folder is restored).
  `./t1 --gtest_filter='ExportWeb*:ProgramScripts*:StageSources*:CompileScripts*'`: fails to compile.
- [ ] **Step 2: Green.** Implement; the filter passes; `./t1 --gtest_filter='RunnerOptions*'` still passes.
- [ ] **Step 3: Commit** `Columba: --export-web options and the scripts it compiles`.

---

### Task 6: One export, from the record to the installed folder

![export-steps](figures/columba-web-export/export-steps.svg)

**How it's built:**
- In `webexport.cpp`: the generated `program.cpp`, the `em++` command lines from a `WebToolchain`, the page from its template, and `exportWeb`, which runs the steps in the figure's order with `runStep` and `Steps` (`--verbose`, lines start with `export-web:`).
- **The shipped program:** `writeShippedProgram` fills `<temp>/program/`. It copies the folder's files except `*.pg`, `*.pgc`, `save/` and `out`/`temp` when inside it, then writes the `files` and `handlers` from `compileScripts` at their paths. It is packed with `--preload-file <temp>/program@/program`. An `@` in a source path is written `@@`.
- The stale check: `staleReason(<tree>/libColumbaWebRunner.a's own time as exe, linkInputs, headers from the .d files, "the engine changed since ColumbaWebRunner was built: run make ColumbaWebRunner in <tree>")`.
- `gen_natives.pg` runs with `COLUMBA_BOOTSTRAP` (Task 4) only when an outcome is compiled.
- The temp folder's files: `stage/`, `program/`, `natives.sz`, `natives.cpp`, `program.cpp`, their `.o`/`.d`, `columba.js`, `columba.wasm`, `columba.data`, `index.html`; marker `.columba_web_temp`. `<out>` gets the four page files and a `.columba_web` marker.
- `<out>` checked first with `reusableDirRefusal(out, ".columba_web", "--export-web")`; the temp folder with `reusableDirRefusal(temp, ".columba_web_temp", "--temp")`.
- `main.cpp`: with `options.exportWeb` set, return `webexport::run(options)` before any window.
- Output on success: `Exported <out> (threads)` or `(no threads)`, `<n> scripts and <m> handler programs compiled`, then the interpreted natives as `--export` prints them.

**Files:**
- Modify: `/examples/Columba/webexport.h`, `/examples/Columba/webexport.cpp`, `/examples/Columba/main.cpp`, `/test/webexport.cc`

**Interfaces:**
- Consumes: Tasks 1, 2, 4, 5. The page template's placeholders (Task 7): `@TITLE@`, `@STAMP@`, `@NEEDS_THREADS@` (`true`/`false`).
- Produces:

```cpp
namespace pg::webexport {
    // program.cpp: #include "webprogram.h" and the definition of pg::columbaWebProgram
    std::string programSource(const WebProgram& program);
    std::vector<std::string> compileCommand(const WebToolchain& tc, const std::filesystem::path& source,
                                            const std::filesystem::path& object, const std::filesystem::path& depfile);
    // <dir>/program: the folder's assets (no .pg, .pgc, save/, out, temp) and the compiled files and handlers
    std::string writeShippedProgram(const std::filesystem::path& folder, const std::filesystem::path& out,
                                    const std::filesystem::path& temp, const CompiledProgram& compiled,
                                    const std::filesystem::path& dir);
    // shipped: <temp>/program, packed at /program
    std::vector<std::string> linkCommand(const WebToolchain& tc, const std::vector<std::filesystem::path>& objects,
                                         const std::filesystem::path& shipped,
                                         const std::filesystem::path& output);   // output: <temp>/columba.js
    // 12 hex chars of aot::hashOf over the three files' bytes
    std::string pageStamp(const std::filesystem::path& js, const std::filesystem::path& wasm, const std::filesystem::path& data);
    std::string pageSource(const std::string& pageTemplate, const std::string& title, const std::string& stamp, bool threads);
    // The whole export: 0 written, 1 not (what failed printed), as --export
    int run(const RunnerOptions& options);
}
```

- The stamp: `aot::hashOf` (FNV-1a, `/src/Engine/Compiler/aot/typed_sz.cpp:902`) of the three files' bytes in order, first 12 hex chars. It only has to change when a file does, so a new `.wasm` never meets an old `.js`.

- [ ] **Step 1: Red.** `/test/webexport.cc`: `ProgramSourceDefinesTheProgram` (the text holds `pg::columbaWebProgram` and the escaped paths), `ShippedProgramHasNoSource` (folder with main.pg, hooks/a.pg, an old lib.pgc, img.png, save/s.sz, and the `out` inside it: the shipped folder holds img.png, the compiled main.pgc, hooks/a.pgc, lib.pgc, main.pg.handlers/, and nothing else), `LinkCommandPacksTheShippedFolder` (holds `--preload-file <shipped>@/program` and each engine file, no `--exclude-file`), `LinkCommandEscapesAt` (shipped `/tmp/a@b c/program`: `--preload-file /tmp/a@@b c/program@/program` as one argument), `PageSourceFillsThePlaceholders` (no `@` placeholder left; `true`/`false` as asked), `PageStampChangesWithAFile`, `RunRefusesAThreadsMismatch` (a scratch tree record with `threads: false` given as the threaded tree: exit 1, message names the tree and `-DWEB_THREADS=ON`), `RunRefusesAForeignOutFolder` (out has `x.txt` and no marker: exit 1, nothing written). `./t1 --gtest_filter='ProgramSource*:ShippedProgram*:LinkCommand*:PageSource*:PageStamp*:Run*'`: fails to compile.
- [ ] **Step 2: Green.** Implement; the filter passes.
- [ ] **Step 3: Check by hand** (the author builds `make Columba` in `/release` first): `release/columba/columba --export-web /tmp/boids-web --verbose examples/Columba/samples/boids/main.pg` exits 0, prints each `export-web:` step with its command, and `/tmp/boids-web` holds `index.html columba.js columba.wasm columba.data .columba_web`. The same with `--no-threads` into `/tmp/boids-web-nt`.
- [ ] **Step 4: Commit** `Columba: --export-web compiles, links and installs a page`.

---

### Task 7: The page

![page-states](figures/columba-web-export/page-states.svg)

**How it's built:**
- `/examples/Columba/web/index.html.in` (new), a slimmed copy of `/examples/Chronicle/web/index.html.in` without the bug report, analytics and Chronicle's colours: `@TITLE@` in `<title>`, the three files loaded as `columba.js?v=@STAMP@` (`locateFile` adds the stamp to `.wasm`/`.data`), `var needsThreads = @NEEDS_THREADS@;`.
- Canvas `display:block; width:100vw; height:100vh` (`100dvh` where supported), `touch-action:none`, `tabindex="0"`; a click or touch on it calls `canvas.focus()`.
- Status line over the canvas: `Loading...` until `Module.onRuntimeInitialized`; on `Module.onAbort` or a `main.pg failed` line from `Module.printErr` (the runner's `LOG_ERROR` text `<script> failed to run, closing`), the line shows the error and stays.
- Threads and `crossOriginIsolated` false: framed (`window.self !== window.top`): `<title> cannot run inside this frame: the browser gives it no threads here.` and the "Open in its own tab" link (`target=_blank`, `href=location.href`); not framed: `<title> cannot start here: this page is not cross-origin isolated. The server must send Cross-Origin-Opener-Policy: same-origin and Cross-Origin-Embedder-Policy: require-corp.` The script is not loaded in either case.
- `?info` in the page URL: `Module.arguments = ['--info']`.

**Files:**
- Create: `/examples/Columba/web/index.html.in`
- Modify: `/test/webexport.cc`

- [ ] **Step 1: Red.** `PageTemplateHasThePlaceholders` (the real template read from `PG_SOURCE_DIR`: contains `@TITLE@`, `@STAMP@`, `@NEEDS_THREADS@`, `crossOriginIsolated`, `Cross-Origin-Embedder-Policy: require-corp`, `--info`, and no `chronicle` in any case). Fails (file missing).
- [ ] **Step 2: Green.** Write the template; the test passes. Re-export `/tmp/boids-web` (Task 6 step 3).
- [ ] **Step 3: Commit** `Columba: the exported page`.

---

### Task 8: The natives sample, the end-to-end check, the docs

**How it's built:**
- `/examples/Columba/samples/natives/` (new): `main.pg` draws a grid of squares whose colours a hook recomputes each frame. Its natives:
  - `hooks/shade.pg`: `native fun shade(x: int, y: int, t: float) -> float`, which the C++ writer handles;
  - `main.pg`: `native fun pulse(t: float) -> float`, called from an `onDelta` function handler (Review Focus 1);
  - `hooks/shade.pg`: `native fun named(i: int)` with an `import` inside its body, so it stays interpreted and the export names it.
  The program saves a frame counter in `sysData` (to check saves).
- `/examples/Columba/web/check.mjs` (new, node + playwright-core, run from the scratchpad's `node_modules`): serves a folder on 127.0.0.1 (node `http`, with or without the two headers), opens it in headless Chrome (`--use-angle=swiftshader --enable-unsafe-swiftshader --ignore-gpu-blocklist`), and checks, printing one `ok`/`FAIL` line each:
  - the canvas has non-black pixels after 3 s;
  - with `?info`: the console has `native fun 'shade': C++` and `native fun 'pulse': C++`, and no `another version of the script`;
  - after a reload, the frame counter went on (read from the console line the sample prints at start);
  - the page compiled nothing: the console has no `Failed to compile` and no `has no hook program`, and the `onDelta` handler system (the one calling `pulse`) ran (its line in the console);
  - framed in a second page served without the headers: the `--no-threads` export runs; the threaded export shows `cannot run inside this frame`.
  Usage: `node examples/Columba/web/check.mjs <threaded out> <no-threads out>`.
- Docs: `/examples/Columba/README.md` gets a "Web" section (the command and its options, build `ColumbaWebRunner` in `/em` and `/em-nothreads` first, the two headers, `--no-threads` for an article's frame, what the web leaves out: `os`, hot reload, `args`; that the page holds the bytecode and no source; and saves under `/save/<name>/`); `/docs/compiler/EXPORT.md` gets one line pointing to it under "What is not in it"; `/examples/Columba/TODO.md` phase 4 updated (the export built; next: one save storage for both web builds).

**Files:**
- Create: `/examples/Columba/samples/natives/main.pg`, `/examples/Columba/samples/natives/hooks/shade.pg`, `/examples/Columba/web/check.mjs`
- Modify: `/examples/Columba/README.md`, `/docs/compiler/EXPORT.md`, `/examples/Columba/TODO.md`

- [ ] **Step 1: Red.** Export the sample both ways (`--export-web /tmp/natives-web` and `--no-threads` into `/tmp/natives-web-nt`); run `check.mjs`: before the sample's natives are right the `?info` check fails. The export's last line names `named` as interpreted.
- [ ] **Step 2: Green.** Every `check.mjs` line is `ok` for both exports. `release/columba/columba examples/Columba/samples/natives/main.pg --quit-after 3` runs on the desktop.
- [ ] **Step 3:** The author runs `t1`, `test_compiler`, `test_aot`, `test_chronicle`: all pass.
- [ ] **Step 4: Commit** `Columba: natives sample, web check and docs for --export-web`.

---

## Worked example

`examples/Columba/samples/natives`, exported for the site's `/demos/` (threads):

```
$ release/columba/columba --export-web ~/Documents/AstroTest/public/demos/natives examples/Columba/samples/natives
Exported /home/corse/Documents/AstroTest/public/demos/natives (threads)
2 scripts and 1 handler program compiled
native fun 'named' stays interpreted (hooks/shade.pg:14: has no typed AST form)
```

and for an article's frame:

```
$ release/columba/columba --export-web --no-threads ~/Documents/AstroTest/public/embeds/natives examples/Columba/samples/natives
Exported /home/corse/Documents/AstroTest/public/embeds/natives (no threads)
2 scripts and 1 handler program compiled
native fun 'named' stays interpreted (hooks/shade.pg:14: has no typed AST form)
```

Its `columba.data` holds `/program/main.pgc`, `/program/hooks/shade.pgc` and `/program/main.pg.handlers/<line>_<column>.pgc` (the `onDelta` handler), with no `.pg` in it.

The page at `/demos/natives/?info` logs `native fun 'shade': C++` and `native fun 'pulse': C++`. Its saves are in `/save/natives/` of the site's storage, apart from any other demo's. (Expected output, written before the code: the exact reason text is the typer's.)
