# Columba Runner, Phase 1 (the binary) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `columba path/to/main.pg` opens a window from any directory and runs a file-per-hook PgScript program whose paths are relative to its own folder, with every engine module reachable from every script.

**Architecture:** An engine-level "engine root" (default empty = today's behaviour) makes the boot reads (`res/logManager.pg`, `res/None.png`, `res/setupRenderer.pg`, `res/sysRegister.pg`) come from the runner's own folder. The program root is the process working directory: the runner changes into the folder of `main.pg` before the engine starts, so every opener in the engine (stb, FreeType, SDL_mixer, ifstreams, imports) resolves program paths with no change. `Window::initEngine` registers `renderer`, `input`, `log` and `theme` as shared VM modules, so every VM made after it has them. Two attach bugs are fixed on the way.

**Tech Stack:** C++17, CMake, SDL2, googletest (`t1`), PgScript (`tools/component_generator.pg`).

**Spec:** `/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md` (phase 1 of section "Phases"; sections 1 and 3). Phases 2, 3 and 4 get their own plans.

**Departure from the spec (my call):** the spec says program paths "go through a program root the runner sets". This plan makes that root the process working directory, set by the runner, instead of routing every file opener through a resolver; behaviour for other hosts is unchanged, as the spec requires. Saves (`save/`) and `.pgc` files therefore land in the program's folder.

## Global Constraints

- Work on the `Chronicle` branch in `/home/corse/Documents/PgEngine`; parallel sessions share the tree: no `git stash`, no whole-file rewrites of shared files, commit only the files a task touches (`git commit -- <paths>`).
- Builds: `make <target>` in `/release` (native, Release). No bare `-j`; `-j4` only if the author allows it this session. The author may prefer to run builds and tests themselves: then give the `!`-prefixed command and wait.
- Tools and code generation in PgScript, never Python.
- `test_compiler`, `t1` and `test_chronicle` keep passing (`t1` must run from `/release`).
- Hosts that never set an engine root keep reading every file from the current directory, exactly as today.
- `os` is compiled into the runner only, never into an engine library.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- **A `main.pg` that does not exist or is a folder**: `VM::interpretFromFile` is silent on a missing file (empty file, OK result), so without a check the user gets an empty window. Expected: `columba: cannot open <path>` on stderr, exit code 1, no window. Test in Task 6.
- **A relative script path given from another directory** (`cd /tmp && columba ../x/main.pg`, a path with spaces): it must be made absolute before the runner changes directory. Test in Task 7.
- **Engine files missing both next to the binary and in the current directory**: expected a message naming both places and exit 1, not a black window. Test in Tasks 1 and 6.
- **A syntax or runtime error at the top level of `main.pg`**: expected the error with its line on the terminal and exit code 1, not an empty window left open. Test in Task 6.
- **Existing games after the `initEngine` change** (every hook VM now gets four more modules): BlockBreaker run from the repo root behaves as before, and `test_chronicle`'s time does not grow measurably. Check in Task 2.

---

## File Structure

| File | Responsibility |
|---|---|
| Create `/src/Engine/Files/enginepaths.h`, `.cpp` | Engine root setting, `enginePath`, `findEngineRoot`, `executableDir` |
| Modify `/src/Engine/engine.h`, `engine.cpp` | `EngineConfig::engineRoot`, applied at the start of `exec` |
| Modify `/src/Engine/window.cpp`, `/src/Engine/Init/rendersystems.cpp` | Boot reads through `enginePath`; `__engineRoot` global on the window VM |
| Create `/src/Engine/Init/scriptmodules.h`, `.cpp` | `registerScriptModules`: shared `renderer`, `input`, `log`, `theme` |
| Modify `/src/Engine/ECS/ecsnativemodule.h:614-621` | Module-level `attachComp` uses the attach registry |
| Modify `/src/Engine/Compiler/componentattach.h`, `/tools/component_generator.pg` | `constant::Vector4D` fields parsed by generated attach handlers |
| Create `/examples/Columba/runneroptions.h`, `.cpp` | Command line parsing, no engine dependency |
| Create `/examples/Columba/main.cpp`, `application.h`, `application.cpp` | The runner |
| Create `/examples/Columba/engine/res/{logManager,setupRenderer,sysRegister}.pg` | The runner's own boot scripts |
| Create `/examples/Columba/samples/hooks/` | Phase 1 exit-test program |
| Create `/examples/Columba/README.md` | Usage |
| Modify `/CMakeLists.txt` | `Columba` target + engine files copy; new sources in the engine and `t1` lists |
| Create `/test/enginepaths.cc`, `/test/scriptmodules.cc`, `/test/scriptattach.cc`, `/test/runneroptions.cc` | `t1` tests |

---

### Task 1: Engine root

**Files:**
- Create: `/src/Engine/Files/enginepaths.h`, `/src/Engine/Files/enginepaths.cpp`
- Modify: `/src/Engine/engine.h:27-58` (EngineConfig), `/src/Engine/engine.cpp:420` (start of `exec`, all three platform branches)
- Modify: `/src/Engine/window.cpp:93` and `:356`, `/src/Engine/Init/rendersystems.cpp:21` and `:23`
- Modify: `/CMakeLists.txt` (add `enginepaths.cpp` to `ENGINESOURCE` ~line 311 and `MINIMAL_ENGINESOURCE` ~line 227; add `test/enginepaths.cc` to `t1` ~line 1719)
- Test: `/test/enginepaths.cc`

**Interfaces:**
- Produces (namespace `pg`):
  - `void setEngineRoot(const std::string& root);` stores `root` with exactly one trailing `/` (empty stays empty)
  - `const std::string& engineRoot();`
  - `std::string enginePath(const std::string& relative);` returns `engineRoot() + relative`
  - `std::string findEngineRoot(const std::string& exeDir, const std::string& cwd);` returns the first of `exeDir`, `cwd` that contains both `res/logManager.pg` and a `shader/` folder, as an absolute path with a trailing `/`; `""` when neither does
  - `std::string executableDir();` folder of the running binary (Linux `/proc/self/exe`, Windows `GetModuleFileNameW`), `""` when unknown
  - `EngineConfig::engineRoot` (`std::string`, default `""`)

- [ ] **Step 1: Write the failing tests** in `/test/enginepaths.cc` (gtest, `MockLogger logger;` as in `/test/componentproxy.cc`; reset with `setEngineRoot("")` at the end of each test):
  - `engine_paths_test.empty_root_keeps_relative_paths`: `enginePath("res/None.png") == "res/None.png"`.
  - `engine_paths_test.root_gets_one_trailing_slash`: after `setEngineRoot("/opt/columba")` and after `setEngineRoot("/opt/columba/")`, `enginePath("shader/default.vs") == "/opt/columba/shader/default.vs"`.
  - `engine_paths_test.finds_root_next_to_binary_first`: make two temp folders (`std::filesystem::temp_directory_path()`), both with `res/logManager.pg` and `shader/`; `findEngineRoot(a, b)` is `a` + `/`.
  - `engine_paths_test.falls_back_to_cwd`: exe folder empty, cwd complete → cwd + `/`.
  - `engine_paths_test.a_folder_without_shaders_is_not_a_root`: exe folder has `res/logManager.pg` only, cwd has nothing → `""`.

- [ ] **Step 2: Run them to see them fail**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='engine_paths_test.*'`
  Expected: build fails (`enginepaths.h` missing).

- [ ] **Step 3: Implement `enginepaths.h/.cpp`** with the signatures above (a file-static `std::string`, `std::filesystem` for the checks).

- [ ] **Step 4: Route the boot reads.**
  - Window constructor: before `res/logManager.pg` runs, define the global `__engineRoot` (string, `vm->createString(engineRoot())`) on the window VM; then `vm->interpretFromFile(enginePath("res/logManager.pg"))`.
  - `window.cpp:356`: `enginePath("res/sysRegister.pg")`.
  - `rendersystems.cpp:21`: `createSystem<MasterRenderer>(enginePath("res/None.png"))`; `:23`: `enginePath("res/setupRenderer.pg")`.
  - `EngineConfig` gets `std::string engineRoot = "";`; `Engine::exec` calls `setEngineRoot(config.engineRoot)` first, on every platform branch, before `initializeWindow`.

- [ ] **Step 5: Run the tests**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='engine_paths_test.*'`
  Expected: 5 PASS. Then `./t1` in full: same pass count as before plus 5.

- [ ] **Step 6: Commit** `enginepaths.h/.cpp`, `engine.h/.cpp`, `window.cpp`, `rendersystems.cpp`, `CMakeLists.txt`, `test/enginepaths.cc`: "Engine: an engine root the boot files are read from".

---

### Task 2: Every module in every VM

**Files:**
- Create: `/src/Engine/Init/scriptmodules.h`, `/src/Engine/Init/scriptmodules.cpp`
- Modify: `/src/Engine/window.cpp` (`initEngine`, after `registerAudioSystem` at ~:350 and before `res/sysRegister.pg` runs)
- Modify: `/CMakeLists.txt` (`scriptmodules.cpp` in `ENGINESOURCE` only; it needs the renderer, so not the minimal list; `test/scriptmodules.cc` in `t1`)
- Test: `/test/scriptmodules.cc`

**Interfaces:**
- Consumes: `EntitySystem::registerCustomVmModule` (template body in `/src/Engine/ECS/entitysystem_vm_modules.h`, include it in the `.cpp`), `RendererNativeModule(MasterRenderer*)`, `InputModuleVM(Input*)`, `LogNativeModule(std::shared_ptr<Logger::LogSink>)`, `ThemeNativeModule(ThemeSystem*)`.
- Produces: `void registerScriptModules(EntitySystem* ecs, VM* bootVm, MasterRenderer* renderer, Input* input, std::shared_ptr<Logger::LogSink> logSink);` It registers `renderer`, `input` and `log` (and `theme` when `ecs->getSystem<ThemeSystem>()` exists) with `registerCustomVmModule`, so every VM set up afterwards gets them. It also adds `input` and `theme` directly to `bootVm`, which was set up before they existed (`renderer` and `log` are already there).

- [ ] **Step 1: Write the failing tests** in `/test/scriptmodules.cc`. The setup follows `/test/theme.cc:105-113`: `EntitySystem ecs; MasterRenderer renderer; Input input; ecs.createSystem<ThemeSystem>();`, a terminal sink, then `registerScriptModules(&ecs, bootVm.get(), &renderer, &input, sink)`. VMs go on the heap (`std::make_unique<VM>()`).
  - `script_modules_test.a_vm_set_up_later_has_every_module`: a new VM, `ecs.setupVm(*vm)`, then `interpretFromText("import \"renderer\"\nimport \"input\"\nimport \"log\"\nimport \"theme\"\nvar k = KEY_SPACE\n")` returns `InterpretResult::OK` and `k` is an int.
  - `script_modules_test.the_boot_vm_gets_input_and_theme`: `bootVm` was set up (`ecs.setupVm`) before the call. After the call, `import "input"` and `import "theme"` on it return OK.

- [ ] **Step 2: Run them to see them fail**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='script_modules_test.*'`
  Expected: build fails (`scriptmodules.h` missing).

- [ ] **Step 3: Implement `registerScriptModules`** and call it from `Window::initEngine` with `masterRenderer`, `inputHandler` and the terminal sink (`*static_cast<std::shared_ptr<pg::Logger::LogSink>*>(terminalSink)`).

- [ ] **Step 4: Run the tests**
  Run: `cd /release && make t1 && ./t1`
  Expected: the 2 new tests PASS, nothing else changes.

- [ ] **Step 5: Check existing games** (Review Focus 5).
  Run: `cd /release && make BlockBreaker test_chronicle && cd .. && ./release/BlockBreaker` (play a few seconds: the paddle moves, the ball breaks bricks), then `cd /release && time ./test_chronicle`.
  Expected: BlockBreaker unchanged. `test_chronicle` passes, and its time stays within a few seconds of its time before this task (about 1.5 min).

- [ ] **Step 6: Commit** `scriptmodules.h/.cpp`, `window.cpp`, `CMakeLists.txt`, `test/scriptmodules.cc`: "Engine: renderer, input, log and theme in every script VM".

---

### Task 3: `ecs.attachComp` uses the attach registry

**Files:**
- Modify: `/src/Engine/ECS/ecsnativemodule.h`, at the module-level `attachComp` (~:569-696), right after the entity null check (~:614-620)
- Modify: `/CMakeLists.txt` (`test/scriptattach.cc` in `t1`)
- Test: `/test/scriptattach.cc`

**Interfaces:**
- Consumes: `ComponentAttachRegistry::instance().findHandler(name)` → `ComponentAttachFunc` or `nullptr` (`/src/Engine/Compiler/componentattach.h:21-56`).
- Produces: `attachComp(entityOrId, "Name", k, v, ...)` builds the real C++ component when a handler is registered for `"Name"` (short names: `Position`, `Simple2DObject`, `Texture2D`, `TTFText`, ...). Otherwise it makes a StandardComponent, as today.

- [ ] **Step 1: Write the failing test** `script_attach_test.module_attach_comp_builds_registered_components`. Setup: `EntitySystem ecs; MasterRenderer renderer; ecs.createSystem<PositionComponentSystem>(); ecs.createSystem<Simple2DObjectSystem>(&renderer);`, a heap VM, `ecs.setupVm(*vm)`. Script:
  ```
  import "ecs"
  var e = createEntity()
  attachComp(e, "Position", "x", 12, "y", 34)
  attachComp(e, "Health", "hp", 10)
  var id = e.__entityId
  ```
  Assert: result OK; the entity `id` has a `PositionComponent` with `x == 12` and `y == 34`; it has a StandardComponent `Health` (as today).

- [ ] **Step 2: Run it to see it fail**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='script_attach_test.*'`
  Expected: FAIL. No `PositionComponent` is attached; the module path made a StandardComponent named `Position`.

- [ ] **Step 3: Implement.** After the entity null check, insert:
  ```cpp
  if (auto handler = ComponentAttachRegistry::instance().findHandler(componentName))
      return makeBoolValue(handler(vm, ecsRefCopy, entity, argCount - 2, args + 2));
  ```

- [ ] **Step 4: Run the tests**
  Run: `cd /release && make t1 && ./t1`
  Expected: PASS, no other change.

- [ ] **Step 5: Commit** `ecsnativemodule.h`, `CMakeLists.txt`, `test/scriptattach.cc`: "PgScript: ecs.attachComp builds a registered component".

---

### Task 4: Colours in generated attach handlers

**Files:**
- Modify: `/src/Engine/Compiler/componentattach.h` (`detail` namespace, next to `extractFloatArg` ~:61-102)
- Modify: `/tools/component_generator.pg` (the attach-handler field branches, ~:1061-1115)
- Regenerate: the committed seed `/src/Engine/Components/generated/` via `make SnapshotComponents` in `/release`
- Test: `/test/scriptattach.cc`

**Interfaces:**
- Produces: `constant::Vector4D detail::extractVector4DArg(VM* vm, Value* args, int index, const constant::Vector4D& fallback);`
  - It accepts a vector of 3 or 4 numbers (int or double; `[r, g, b]` gets alpha 255) or a table with `x`, `y`, `z` and an optional `w` (the same shape the generated proxy setter takes; `w` missing gives 255).
  - Anything else logs an error and returns `fallback`.
  - Every generated attach handler with a `constant::Vector4D` field (Simple2DObject, RoundedRect2DObject, HatchRect2DObject, DottedLine2DObject, Icon, TTFText) then reads it by its field name (`colors`).

- [ ] **Step 1: Write the failing tests** in `/test/scriptattach.cc`, with the same setup as Task 3:
  - `script_attach_test.simple2dobject_takes_rgba_colors`: `e.attachComp("Simple2DObject", "shape", "Square", "colors", [10, 20, 30, 40])`, then `getColors()` is `{10, 20, 30, 40}`.
  - `script_attach_test.three_colors_get_full_alpha`: `"colors", [10.5, 20, 30]` gives `{10.5, 20, 30, 255}`.
  - `script_attach_test.a_table_color_is_read_like_the_proxy`: `"colors", {x: 1, y: 2, z: 3, w: 4}` gives `{1, 2, 3, 4}`.
  - `script_attach_test.a_bad_color_keeps_the_default`: `"colors", "red"` keeps `{255, 255, 255, 255}` and the attach still succeeds.

- [ ] **Step 2: Run them to see them fail**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='script_attach_test.*'`
  Expected: the four colour tests FAIL (colours stay white).

- [ ] **Step 3: Implement** `extractVector4DArg`. In the generator, add a branch for `fieldType == "constant::Vector4D"` beside the enum branch. It emits `<field> = detail::extractVector4DArg(vm, args, i + 1, <field>);` under the same `if`/`else if (key == "<field>")` chain.

- [ ] **Step 4: Run the tests** (the native build regenerates the components from the generator)
  Run: `cd /release && make t1 && ./t1`
  Expected: all PASS.

- [ ] **Step 5: Refresh the committed seed**
  Run: `cd /release && make SnapshotComponents && git -C .. diff --stat src/Engine/Components/generated/`
  Expected: only the `*.serialization.cpp` files of the six components above change, each gaining the `colors` branch.

- [ ] **Step 6: Commit** `componentattach.h`, `tools/component_generator.pg`, the changed generated files and `test/scriptattach.cc`: "PgScript: attachComp reads a component's colours".

---

### Task 5: Runner command line

**Files:**
- Create: `/examples/Columba/runneroptions.h`, `/examples/Columba/runneroptions.cpp`
- Modify: `/CMakeLists.txt` (add `examples/Columba/runneroptions.cpp` and `test/runneroptions.cc` to `t1`, and `examples/Columba` to t1's include dirs)
- Test: `/test/runneroptions.cc`

**Interfaces:**
- Produces:
  ```cpp
  struct RunnerOptions
  {
      std::string script;                    // as given, not yet made absolute
      int width = 1280;
      int height = 720;
      std::optional<pg::VmOptimizationLevel> level;   // none = the engine's default
      bool watch = true;                     // --no-watch sets false
      double quitAfter = 0.0;                // --quit-after S, seconds; 0 = never (for tests)
  };
  // false and a one-line message in `error` on a bad command line
  bool parseRunnerOptions(int argc, char** argv, RunnerOptions& out, std::string& error);
  std::string runnerUsage();                 // the usage text below
  ```
  Usage text:
  ```
  usage: columba [options] <main.pg>
    --width W --height H   window size (default 1280x720)
    -O0 -O1 -O2 -O3        script optimization level
    --no-watch             do not reload changed scripts
    --quit-after S         close the window after S seconds
  ```

- [ ] **Step 1: Write the failing tests** `runner_options_test.*`:
  - `defaults`: `{"columba", "main.pg"}` gives script `main.pg`, 1280x720, no level, watch on, quitAfter 0.
  - `all_options`: `{"columba", "--width", "800", "--height", "600", "-O1", "--no-watch", "--quit-after", "2.5", "game/main.pg"}` gives every field set accordingly, with level `O1`.
  - `missing_script`: `{"columba"}` returns false, and `error` contains `no script`.
  - `bad_number`: `{"columba", "--width", "wide", "main.pg"}` returns false, and `error` contains `--width`.
  - `two_scripts`: `{"columba", "a.pg", "b.pg"}` returns false.
  - `unknown_option`: `{"columba", "--fast", "main.pg"}` returns false, and `error` contains `--fast`.

- [ ] **Step 2: Run them to see them fail**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='runner_options_test.*'`
  Expected: build fails (`runneroptions.h` missing).

- [ ] **Step 3: Implement** `parseRunnerOptions` and `runnerUsage`. The parsing uses no engine code beyond the `VmOptimizationLevel` enum (`/src/Engine/ECS/entitysystem.h:46`).

- [ ] **Step 4: Run the tests**
  Run: `cd /release && make t1 && ./t1 --gtest_filter='runner_options_test.*'`
  Expected: 6 PASS.

- [ ] **Step 5: Commit** `runneroptions.h/.cpp`, `CMakeLists.txt`, `test/runneroptions.cc`: "Columba: the runner's command line".

---

### Task 6: The `columba` binary

**Files:**
- Create: `/examples/Columba/main.cpp`, `/examples/Columba/application.h`, `/examples/Columba/application.cpp`
- Create: `/examples/Columba/engine/res/logManager.pg` (a copy of `/res/logManager.pg`)
- Create: `/examples/Columba/engine/res/sysRegister.pg` (one line: `import "ecs"`)
- Create: `/examples/Columba/engine/res/setupRenderer.pg`. It has every `loadShader` line of `/res/setupRenderer.pg`, with each path prefixed by the `__engineRoot` global (`__engineRoot + "shader/default.vs"`), and no `loadTexture` lines.
- Modify: `/CMakeLists.txt`, in the native `else()` branch next to `BlockBreaker` (~line 1560)

**Interfaces:**
- Consumes: Task 1 (`setEngineRoot` through `EngineConfig::engineRoot`, `findEngineRoot`, `executableDir`), Task 2 (modules are already shared by the time setup runs), Task 5 (`RunnerOptions`).
- Produces:
  - `class ColumbaApp { public: ColumbaApp(const RunnerOptions& options, const std::string& scriptPath, const std::string& engineRoot); int exec(); };`
  - `scriptPath` is absolute.
  - `exec` returns 1 when `main.pg` failed to run, otherwise the engine's code.

CMake block (exact):
```cmake
        add_executable(Columba examples/Columba/main.cpp)
        set_target_properties(Columba PROPERTIES
            OUTPUT_NAME columba
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/columba)
        target_include_directories(Columba PUBLIC examples/Columba)
        target_sources(Columba PRIVATE
            examples/Columba/application.cpp
            examples/Columba/runneroptions.cpp
            src/Engine/Helpers/osmodule.cpp
            src/Engine/Helpers/process.cpp
        )
        target_link_libraries(Columba PRIVATE ColumbaEngine)
        add_custom_command(TARGET Columba POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/examples/Columba/engine/res $<TARGET_FILE_DIR:Columba>/res
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/shader $<TARGET_FILE_DIR:Columba>/shader
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/None.png $<TARGET_FILE_DIR:Columba>/res/None.png
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf $<TARGET_FILE_DIR:Columba>/res/font/Inter_24pt-Regular.ttf
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/font/Inter/OFL.txt $<TARGET_FILE_DIR:Columba>/res/font/OFL.txt
        )
```

Behaviour of `main()`, in this order:
1. Parse options. If parsing fails, print the error and `runnerUsage()` to stderr and exit 2.
2. Make `script` absolute against the current directory. If it is not a regular file, print `columba: cannot open <path>` and exit 1.
3. Compute `findEngineRoot(executableDir(), <current directory>)`. If it is `""`, print `columba: engine files (res/logManager.pg, shader/) not found next to <exeDir> or in <cwd>` and exit 1.
4. `std::filesystem::current_path(<folder of the script>)`.
5. Build `ColumbaApp` and return `exec()`.

What `ColumbaApp`'s setup function does (an `EngineConfig` with the options' width and height and `engineRoot`, app name `"Columba"`):
- Create `TTFTextSystem(window.masterRenderer)` and `registerFont(enginePath("res/font/Inter_24pt-Regular.ttf"), "default")`.
- Call `ecs.enableCollision()`.
- Unless `--no-watch`, and on native builds only, create `ScriptWatcherSystem`.
- Register `os` for every VM with `ecs.registerCustomVmModule("os", OsModule{})`.
- Apply `options.level` with `ecs.setVMOptimizationLevel` when one was given.
- When `quitAfter > 0`, create a small `System<DeltaTime>` that adds up `deltaTime` and pushes a `SDL_WINDOWEVENT` / `SDL_WINDOWEVENT_CLOSE`. Copy the quit from `/examples/Writer/ui/script.cpp:86-89`; check whether `deltaTime` is in ms or s.
- Make the program VM (a `std::unique_ptr<VM>` member of `ColumbaApp`, kept for later phases) and call `ecs.setupVm`.
- Run `interpretFromFile(scriptPath)`. If the result is not OK, log the error, remember the failure and push the same close event.

- [ ] **Step 1: Write the three engine-file scripts and the runner sources**, as described above.
- [ ] **Step 2: Add the CMake block.** Build: `cd /release && make Columba`. Expected: `/release/columba/columba` exists, next to `res/` (the three `.pg` files, `None.png`, `font/`) and `shader/`.
- [ ] **Step 3: An empty program runs.** Run:
  ```
  mkdir -p /tmp/columba-empty && echo 'print("hello from columba")' > /tmp/columba-empty/main.pg
  cd / && /home/corse/Documents/PgEngine/release/columba/columba --quit-after 1 /tmp/columba-empty/main.pg; echo "exit=$?"
  ```
  Expected: a black window for about a second, `hello from columba` in the log, `exit=0`, and no `[ERROR]` lines about missing shaders or `None.png`.
- [ ] **Step 4: The failure paths** (Review Focus 1, 3, 4). Run:
  - `release/columba/columba /tmp/nothere.pg; echo $?` → `columba: cannot open /tmp/nothere.pg`, `1`.
  - `release/columba/columba /tmp; echo $?` → the same message for the folder, `1`.
  - `echo 'var x = (' > /tmp/columba-empty/bad.pg && release/columba/columba /tmp/columba-empty/bad.pg; echo $?` → the compile error with its line, the window closes by itself, `1`.
  - `cp release/columba/columba /tmp/lonely && cd / && /tmp/lonely /tmp/columba-empty/main.pg; echo $?` → the "engine files not found next to /tmp or in /" message, `1`.
- [ ] **Step 5: Commit** `examples/Columba/{main.cpp,application.h,application.cpp,engine/}` and `CMakeLists.txt`: "Columba: a runner that opens a window for a PgScript program".

---

### Task 7: The hooks sample, run from anywhere (phase 1 exit test)

**Files:**
- Create: `/examples/Columba/samples/hooks/main.pg`, `/examples/Columba/samples/hooks/scripts/*.pg`, `/examples/Columba/samples/hooks/pointer.png` (a copy of `/res/object/cursor.png`)
- Create: `/examples/Columba/README.md`
- Modify: `/.gitignore` if needed, so the `*.pgc` files the run writes next to the sample are not committed

**What the sample does.** Every path in it is relative to its `main.pg`, and it needs no C++ beyond the runner:
- `main.pg`:
  - `renderer.loadTexture("pointer", "pointer.png")`.
  - Builds one system, `Squares`, that owns `Square`, with:
    - `onInit("scripts/init.pg")`: makes 5 squares. Each is `attachComp("Position", ...)`, `attachComp("Simple2DObject", "shape", "Square", "colors", [r, g, b])` in five different colours, and `attachComp("Square", "vx", ..., "vy", ...)`.
    - `onDelta("scripts/move.pg")`: moves the squares, bouncing them on the window edges.
    - `onEvent("OnMouseClick", "scripts/click.pg")`: adds a square where the click lands, plus one `Texture2D` entity using `"pointer"`.
  - Uses `input.isKeyPressed(KEY_SPACE)` in `move.pg` to freeze the squares while space is held.
- `README.md`: what `columba` is, usage (the `runnerUsage` text), the installed layout (the binary next to `res/` and `shader/`), the rule that program paths are relative to `main.pg`, and the modules a program can import.

- [ ] **Step 1: Write the sample and the README.**
- [ ] **Step 2: Run it from another directory, with a relative path** (Review Focus 2). Run:
  ```
  cd /tmp && /home/corse/Documents/PgEngine/release/columba/columba --quit-after 5 ../home/corse/Documents/PgEngine/examples/Columba/samples/hooks/main.pg; echo "exit=$?"
  ```
  Expected:
  - five coloured squares (not white) bouncing;
  - `exit=0`;
  - no `[ERROR]` lines;
  - `.pgc` files appear next to the hook scripts, not in `/tmp`.
- [ ] **Step 3: Run it by hand for input.** Run without `--quit-after`, from `/`: a click adds a square and a pointer image, holding space freezes them, and closing the window exits 0.
- [ ] **Step 4: Hot reload of a hook file.** While it runs, change the bounce speed in `scripts/move.pg` and save. Expected: the squares change speed without a restart (this is ScriptRegistry's existing reload).
- [ ] **Step 5: Full regression.** Run: `cd /release && make t1 test_compiler test_chronicle && ./t1 && ./test_compiler && ./test_chronicle`. Expected: all pass.
- [ ] **Step 6: Commit** `examples/Columba/samples/hooks/`, `examples/Columba/README.md` and `.gitignore` if changed: "Columba: the hooks sample, phase 1 exit test".
