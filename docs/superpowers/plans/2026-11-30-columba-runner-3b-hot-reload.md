# Columba Runner, Phase 3b (hot reload that keeps the state) Implementation Plan

> **Parked 2026-11-30** (the author: not needed now, later). Task 1 is done (209312d5). Task 2 was started; its work in progress is saved outside git, see `/examples/Columba/TODO.md`.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Saving a program file while `columba` runs swaps in the new code and keeps the state. F5 restarts the program from scratch.

**Architecture:**
- **Where reloads happen.** The engine cannot add or remove a system while the ECS runs. Taskflow reads its graph's sources once per `run_until`, and `registerSystem`/`deleteSystem` refuse while running. So every reload happens on the main thread, between frames, with the ECS stopped: `ecs.stop()`, apply, `ecs.start()`.
- **The owner.** A new engine class, `ScriptProgram`, owns a program:
  - its `main.pg` and its VM;
  - the systems it built, by name;
  - the entities that existed before it ran;
  - the files it watches.
- **Reloading `main.pg`.** The file is run again, reduced by an AST transform to its system declarations. The builder's `build()` and `onCollision` go through a sink that `ScriptProgram` installs on the ECS. The sink collects the declarations, then applies them all at once:
  - a kept system is rewired: new hooks, the same `sysData`, no `onInit`;
  - a new system is registered;
  - a system that is gone is removed.

**Tech Stack:** C++17, SDL2, PgScript AST transforms (`/src/Engine/ECS/functionhook.cpp`), googletest (`t1`).

**Spec:** `/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md`, section 4 ("Hot reload keeps the state"). Phase 3 is three plans: 3a, the API (done); 3b, this one; 3c, the samples.

**Departures and calls (mine, check them):**
- **Where reloads run.** Reloads run with the ECS stopped for a moment, on the main thread. It is the only safe point to add or remove systems.
- **What triggers a `main.pg` reload.** Any `.pg` file under the program's folder that changes, except a hook file the `ScriptRegistry` already reloads on its own. That covers `main.pg`, the files declaring function handlers, and the modules those import. The folder is polled every 0.25 s and a change waits 100 ms of quiet (`save/` is not watched).
- **What a reload of `main.pg` runs again.** Its imports, `fun`, `class` and `const` declarations, and `var`s whose initializer calls nothing. It also runs every top-level statement that calls `createSystem` or `onCollision`, or names a variable holding a builder. Everything else is not run again: asset loads, entities, trees, fonts.
- **What a kept system keeps and changes.**
  - Kept: its `sysData` and its entities.
  - Changed: its hooks, component defaults and `noSave`.
  - Owned components: if the set of components it owns changed, the reload keeps the old set and prints "press F5 to restart".
- **A removed system** has its components detached from their entities first. Its `sysData` is saved on the way out, as it is at exit.
- **Collisions.** The program's script collisions are removed and declared again on each reload.
- **All or nothing.** A reload whose `main.pg` does not compile, or fails while running, changes nothing and prints the error. The old code keeps running.
- **What F5 does.** It works like closing and running again:
  - every entity made since the program started is removed, collision entities included;
  - every program system is removed, saving its `sysData`;
  - `main.pg` runs from the top in a new VM;
  - the saved `sysData` comes back through `onInit` → load → `onLoad`.
- **Printed lines**, on stdout, prefixed `[columba]`:
  - `reloaded main.pg: 2 kept, 1 added, 0 removed`;
  - `main.pg not reloaded: <error>`;
  - `reloaded scripts/move.pg` (a hook file);
  - `scripts/move.pg not reloaded: <error>`;
  - `restarted`.

## Global Constraints

- Work on `Chronicle` in `/home/corse/Documents/PgEngine`. Parallel sessions share the tree: no stash, no whole-file rewrites of shared files. Commit only the task's files: `git commit -- <paths>`; `git add` a new file first. Never commit `CMakeLists.txt` hunks that are not yours. Today it is clean; check `git diff CMakeLists.txt` before committing it.
- Builds: `cd /release && make -j4 <target>`.
- `t1`, `test_compiler` and `test_chronicle` keep passing. Hosts without a `ScriptProgram` (Chronicle, BlockBreaker) behave as before: with no sink set, `build()` and `onCollision` take today's path.
- No SDL or GL call from an ECS worker; no system added or removed while the ECS runs.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- **A handler's body changes but its position doesn't** (same `line:col`): it must get the new code. The registry dedupes function hooks by key. Test in Task 4 (`a_changed_body_at_the_same_place_reloads`).
- **`main.pg` saved mid-edit with a syntax error, or one that throws while it runs:** nothing changes, an error is reported, and the next good save reloads. Test in Task 4 (`a_broken_main_changes_nothing`).
- **An event handler that is added (or a delta that appears) on a kept system:** it starts receiving events and ticks. The listeners are registered again, not only the maps. Test in Task 2 (`rewiring_adds_and_drops_listeners`).
- **F5 twice, and F5 after a reload:** no duplicate systems or collisions, no entity left over, and `sysData` comes back from the save. Test in Task 5 (`restart_twice_leaves_one_of_each`).
- **A program statement that mixes a declaration with work**, e.g. `for (n : names) { createSystem(n)...build(); createEntity() }`: the whole statement re-runs, so its entities are made again. This is documented in the README rather than silently surprising. Task 6 README.

---

## File Structure

| File | Responsibility |
|---|---|
| Modify `/src/Engine/ECS/system.h/.cpp` | `ScriptSystemSpec`; `StandardSystemImpl::wireHooks/unwireHooks/rewire` |
| Modify `/src/Engine/ECS/ecsnativemodule.h` | `build()` fills a `ScriptSystemSpec`; `build()` and `onCollision` go through the sink when one is set |
| Create `/src/Engine/ECS/scriptdeclarations.h` | `ScriptDeclarations` interface (the sink) and `makeScriptSystem(spec)` |
| Modify `/src/Engine/ECS/entitysystem.h`, `entitysystem_full.cpp`, `entitysystem_minimal.cpp` | the sink pointer; `registerScriptCollision` returns the collision entity's id |
| Modify `/src/Engine/ECS/functionhook.h/.cpp` | `keepSystemDeclarations` AST transform |
| Modify `/src/Engine/ECS/scriptregistry.h/.cpp` | `forgetFunctions()`; `isHookFile(path)` |
| Create `/src/Engine/ECS/scriptprogram.h/.cpp` | `ScriptProgram`: start, redeclare, restart, the folder watch |
| Modify `/src/Engine/engine.h/.cpp` | `setFrameFunction` (main thread, after each frame) |
| Modify `/examples/Columba/application.h/.cpp` | Uses `ScriptProgram`, polls it each frame, F5, the printed lines |
| Modify `/examples/Columba/README.md` | Hot reload and F5 |
| Create `/test/scriptprogram.cc` (add to t1 in `CMakeLists.txt`) | Tests of Tasks 2-5 |

---

### Task 1: `keepSystemDeclarations`

**Files:** `/src/Engine/ECS/functionhook.h/.cpp`; test `/test/functionhook.cc`.

**Interfaces:**
- Produces: `bool keepSystemDeclarations(std::queue<std::shared_ptr<Statement>>& statements, std::string& error);`. It keeps:
  - imports, functions and classes;
  - a `var` whose initializer contains no call. A `const` counts as a `var` here;
  - a `var` whose initializer calls `createSystem` (its name becomes a builder name);
  - any other top-level statement that, anywhere inside it, calls `createSystem` or `onCollision`, or reads a builder name. Builder names are collected in order, so a later statement sees an earlier `var`.

  It drops every other statement. It always returns true.

- [ ] **Step 1: Failing test** `function_hook_test.system_declarations_keep_only_the_systems`. A main.pg compiled with `vm->astTransform = keepSystemDeclarations` on an ECS fixture:
  ```
  import "ecs"
  var speed = 2
  var made = createEntity()
  var s = createSystem("Kept")
  s.onDelta(fun() { sysData.n = 1 })
  s.build()
  createSystem("Chained").build()
  var count = 0
  count = count + 5
  fun f() { return 1 }
  ```
  Expected after the run:
  - `speed` is 2;
  - `made` is undefined (`IS_UNDEFINED(findGlobal)`);
  - `count` is 0, because the assignment statement is dropped;
  - systems named `Kept` and `Chained` exist in the ECS;
  - `getNbEntities()` is unchanged.
- [ ] **Step 2: Run** `make -j4 t1 && ./t1 --gtest_filter='function_hook_test.system_declarations*'`. Expected: FAIL to build (undefined function).
- [ ] **Step 3: Implement** with the file's `walkStatement`/`walkExpression`. A call "calls X" when its caller is `Var` X, or a `Get` whose name is X (`ecs.createSystem`).
- [ ] **Step 4: Run** the filter and the full `./t1`.
- [ ] **Step 5: Commit** "ECS: the system declarations of a program, as an AST transform".

---

### Task 2: A script system's spec, and rewiring a live one

**Files:**
- `/src/Engine/ECS/system.h/.cpp`;
- Create `/src/Engine/ECS/scriptdeclarations.h`;
- `/src/Engine/ECS/ecsnativemodule.h` (`build()`);
- test `/test/scriptprogram.cc` (new, added to t1).

**Interfaces:**
- Produces:
  ```cpp
  struct ScriptSystemSpec            // what createSystem(...)...build() declares
  {
      std::string name;
      std::vector<std::string> components;
      std::unordered_map<std::string, ElementMap> defaults;
      bool save = true;
      std::string initScript, loadScript, executeScript, deltaScript;   // paths or function hook keys
      _S_EventScriptMap eventScripts, deferredEventScripts;
      std::vector<FunctionHookRef> functions;   // compiled by the registry before the system uses them
  };
  StandardSystemImpl* makeScriptSystem(const ScriptSystemSpec& spec);  // new, not registered
  bool loadScriptFunctions(EntitySystem* ecs, const ScriptSystemSpec& spec, StandardSystemImpl* ctx, std::string& error);
  ```
  - `StandardSystemImpl::rewire(const ScriptSystemSpec& spec)` swaps the hooks, the defaults (on its existing `Own<StandardComponent>`s) and `saveable`. It keeps `systemData` and does not run `onInit`. Call it only while the ECS is stopped.
  - `rewire` returns `false` without changing anything when `spec.components` differs (as a set) from the owned components.
  - `addToRegistry` is split: owners, then `wireHooks()`, then `onRegisterFinished()`. `rewire` = `unwireHooks()` + new paths + `wireHooks()`.
    - `wireHooks()` loads the scripts, builds the compiled callbacks, sets `needDelta` and the TickEvent and standard-event listeners, and the deferred drain.
    - `unwireHooks()` clears the compiled callbacks and removes the listeners. It also removes the deferred drain: add a flag so `wireHooks` installs the `_executionQueue` drain once, and the drain checks the flag.
  - `build()` in `ecsnativemodule.h` fills a `ScriptSystemSpec` from the builder fields. Then:
    - when `ecs->scriptDeclarations()` is set, `build()` calls `sink->declareSystem(spec, error)` (a false is a runtime error);
    - otherwise it calls `makeScriptSystem` + `loadScriptFunctions` + `registerSystem`, as today.
- `ScriptDeclarations` (in `scriptdeclarations.h`):
  ```cpp
  struct ScriptDeclarations
  {
      virtual ~ScriptDeclarations() = default;
      virtual bool declareSystem(const ScriptSystemSpec& spec, std::string& error) = 0;
      virtual bool declareCollision(const std::string& compA, const std::string& compB, const std::string& key, std::string& error) = 0;
  };
  ```
  `EntitySystem` gains `void setScriptDeclarations(ScriptDeclarations*)` and `ScriptDeclarations* scriptDeclarations() const` (nullptr default).

- [ ] **Step 1: Failing tests** in `/test/scriptprogram.cc`. The fixture is the standardsystem one: a save file of the test's own, and `step()` = `TickEvent{16}` then `executeOnce`.
  - `script_program_test.rewiring_keeps_sysdata`:
    - build a system from a spec with an onInit hook file `sysData.n = 0` and an onDelta hook file `sysData.n = sysData.n + 1`;
    - step twice;
    - `rewire` with an onDelta hook file `sysData.n = sysData.n + 10`;
    - step once;
    - `n == 12`.
  - `script_program_test.rewiring_adds_and_drops_listeners`:
    - a system with no hooks gets a rewire with `onEvent("Ping", <file setting sysData.p = 1>)` and an onDelta file setting `sysData.d = 1`;
    - after `sendEvent(StandardEvent("Ping"))` and a step, both are 1;
    - a second rewire with no hooks, then the keys are erased (`sysData.p = none` set by hand through `getSystemData().erase`), Ping and a step: neither comes back.
  - `script_program_test.rewiring_other_components_is_refused`: a rewire whose `components` differ returns false and the old hooks still run.
- [ ] **Step 2: Run** them. Expected: build failure (no `ScriptSystemSpec`).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, then the full `./t1`, `./test_chronicle` (StandardSystemImpl wiring is shared) and `/test/standardsystem.cc`'s suite.
- [ ] **Step 5: Commit** "ECS: a script system is declared by a spec, and a live one can be rewired".

---

### Task 3: The registry forgets function hooks; collisions report their entity

**Files:**
- `/src/Engine/ECS/scriptregistry.h/.cpp`;
- `/src/Engine/ECS/entitysystem.h`, `entitysystem_full.cpp`, `entitysystem_minimal.cpp`;
- `/src/Engine/ECS/ecsnativemodule.h` (`onCollision` through the sink);
- tests `/test/scriptregistry.cc`, `/test/standardsystem.cc`.

**Interfaces:**
- Produces:
  - `void ScriptRegistry::forgetFunctions();` drops every `fromFunction` entry. Handles already held keep their code.
  - `bool ScriptRegistry::isHookFile(const std::string& path) const;` is true for a non-function entry whose source path is `path` (compare with `std::filesystem::weakly_canonical` on both sides).
  - `registerScriptCollision(compA, compB, key, error, _unique_id* entityOut = nullptr)` fills `*entityOut` with the collision entity's id.
  - `onCollision` calls `sink->declareCollision(...)` when a sink is set.
- [ ] **Step 1: Failing tests.**
  - `script_registry_test.forgotten_functions_compile_again`:
    - `loadFunction(ref)` gives handle A;
    - rewrite the file with the same handler at the same place but another body;
    - `forgetFunctions()`;
    - `loadFunction(ref)` gives a handle B != A whose bytecode differs.
  - `script_registry_test.a_hook_file_is_known_by_its_path`.
- [ ] **Step 2: Run.** Expected: build failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and `./t1`.
- [ ] **Step 5: Commit** "ECS: the registry forgets function hooks; a script collision tells its entity".

---

### Task 4: `ScriptProgram`: start and redeclare

**Files:** Create `/src/Engine/ECS/scriptprogram.h/.cpp` (in the full engine library, next to `scriptregistry.cpp`); test `/test/scriptprogram.cc`.

**Interfaces:**
- Consumes: Tasks 1-3.
- Produces:
  ```cpp
  struct ReloadReport { bool ok = false; std::string error; int kept = 0, added = 0, removed = 0; std::vector<std::string> notes; };

  class ScriptProgram : public ScriptDeclarations
  {
  public:
      ScriptProgram(EntitySystem* ecs, const std::string& mainPath);
      ~ScriptProgram();                       // unsets the sink; the VM dies after the ECS stops using it
      InterpretResult start();                // takes the entity baseline (first call only), runs main.pg in a new VM
      ReloadReport redeclare();               // the ECS must not be running
      void restart();                         // the ECS must not be running (Task 5)
      std::vector<std::string> changedFiles(); // the folder watch (Task 5)
      VM* vm();
      // ScriptDeclarations
      bool declareSystem(const ScriptSystemSpec& spec, std::string& error) override;
      bool declareCollision(const std::string& compA, const std::string& compB, const std::string& key, std::string& error) override;
  };
  ```
- **`start()`** sets itself as the ECS's sink. Then `declareSystem` creates and registers the system (`makeScriptSystem` + `loadScriptFunctions` + `registerSystem`) and records it by name. `declareCollision` registers it and records the entity.
- **`redeclare()`:**
  - Runs `main.pg` in a fresh VM with `astTransform = keepSystemDeclarations`, in collect mode: `declareSystem` validates and compiles the function hooks, then records the spec; collisions are recorded.
  - Calls `registry.forgetFunctions()` first, so bodies are compiled anew.
  - If the run is not OK, it applies nothing and returns `ok = false` with the error. For the text, capture the log through a sink, or use "see the log above".
  - If the run is OK, it applies everything:
    - a known name → `rewire` (false → a note, "the components of <name> changed: press F5 to restart");
    - a new name → register;
    - a recorded name not declared → detach its owned components from every entity holding them, then `deleteSystem`;
    - the recorded collision entities → removed, then the new collisions registered.
  - The new VM replaces the old one only on success.
- [ ] **Step 1: Failing tests** (write `main.pg` to a temp folder, as `/test/standardsystem.cc` does):
  - `script_program_test.reload_keeps_state_and_swaps_code`:
    - a main declaring `"Counter"` with inline `onInit(fun() { sysData.n = 0 })` and `onDelta(fun() { sysData.n = sysData.n + 1 })`;
    - `start`, step twice;
    - rewrite main with `+ 100` in the delta (the line shifts by one: insert a comment line above);
    - `redeclare` (ok, kept 1), step;
    - `n == 102`.
  - `script_program_test.a_changed_body_at_the_same_place_reloads`: the same, rewriting only the body text on the same line (`+ 1` → `+ 7`) → `n == 9`.
  - `script_program_test.systems_come_and_go`: main with A and B → reload with B and C. `added 1, removed 1, kept 1`; A is gone from `ecs.getSystems()`, C is there.
  - `script_program_test.other_statements_do_not_run_again`: main does `createEntity()` and declares a system. After `redeclare`, `getNbEntities()` is unchanged.
  - `script_program_test.a_broken_main_changes_nothing`:
    - rewrite main with a syntax error → `ok == false`, and the old delta still counts;
    - rewrite it with `throw`-like runtime error after the declaration (`var x = none; x.y = 1` at top level is dropped; use `createSystem(5)`) → `ok == false`, no change;
    - a good rewrite → `ok`.
- [ ] **Step 2: Run** them. Expected: build failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`.
- [ ] **Step 5: Commit** "ECS: a script program reloads its systems and keeps their state".

---

### Task 5: Restart, and the folder watch

**Files:** `/src/Engine/ECS/scriptprogram.h/.cpp`; test `/test/scriptprogram.cc`.

**Interfaces:**
- **`restart()`:**
  - removes every entity not in the baseline;
  - for each recorded system: detaches its components, then `deleteSystem` (its `sysData` is saved);
  - clears the records, calls `forgetFunctions()`, runs `start()` again.
- **`changedFiles()`:**
  - On first call it records the mtimes of every `.pg` under `main.pg`'s folder (recursive, skipping `save/` and dot folders) and returns `{}`.
  - On later calls it returns the files whose mtime changed and has stayed the same for 100 ms.
  - It skips files `ecs->scripts().isHookFile(path)` reports. A new file counts as changed; a removed one does not.
  - `setDebounceMs(int64_t)` exists for tests.
- [ ] **Step 1: Failing tests.**
  - `script_program_test.restart_twice_leaves_one_of_each`:
    - a main with a saved system (onInit `n = 0`, an event `"Up"` adding 1), an entity and an `onCollision` between two owned components (the fixture enables collisions);
    - `start`, Up, step;
    - `restart`, `restart`;
    - exactly one system named so in `getSystems()`;
    - entity count equals the count after the first `start`;
    - `n == 1` (back from the save).
  - `script_program_test.the_watch_sees_main_and_not_hook_files`:
    - a main with a hook file `scripts/d.pg` and a module `lib.pg`;
    - `changedFiles()` primes;
    - touch `main.pg` and `scripts/d.pg` (`fs::last_write_time(p, now + 2s)`);
    - with debounce 0, the next call returns only `main.pg`.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`.
- [ ] **Step 5: Commit** "ECS: a script program restarts, and sees its files change".

---

### Task 6: The runner reloads; F5; README

**Files:**
- `/src/Engine/engine.h/.cpp`: `Engine& setFrameFunction(std::function<void(EntitySystem&, Window&)>)`, called after `mainWindow->render()` in the desktop loop and in the web loop function;
- `/examples/Columba/application.h/.cpp`;
- `/examples/Columba/README.md`.

**Interfaces:**
- **Setup.** `ColumbaApp` holds `std::unique_ptr<ScriptProgram>` instead of `programVm`. The setup function makes it and calls `start()`.
- **Frame function** (native builds, only with `--watch` on, which is the default):
  - Every 0.25 s, `changedFiles()`. If any changed: `ecs.stop()`, `redeclare()`, `ecs.start()`, then print the report line.
  - F5 goes up→down, read from `window.getInputHandler()`: `ecs.stop()`, `restart()`, `ecs.start()`, then print `restarted`. F5 works without `--watch` too.
- **Hook files.** The registry's reload callback prints `reloaded <path>` or `<path> not reloaded: <error>`. Paths are relative to the program folder.
- **Shutdown.** At teardown, stop the ECS before the program dies (the phase 1 rule).
- [ ] **Step 1: Build** `make -j4 Columba` and run `samples/inline` headless. Edit `main.pg`'s delta speed with `sed` while it runs: the `[columba] reloaded main.pg: 1 kept, 0 added, 0 removed` line shows. Two screenshots show the squares moving at the new speed and the click count unchanged.
- [ ] **Step 2: F5 check.** Send F5 to the window (XTest through ctypes, as `closewin.py` does for close, scratchpad). Expected: `restarted`, and the squares are back at their starting places.
- [ ] **Step 3: README section** "Hot reload":
  - what reloads and what is kept;
  - what `main.pg` runs again (the rule of Task 1, and the advice to keep declarations in statements of their own);
  - F5;
  - the printed lines;
  - changing the owned components needs F5.

  Remove the old sentence "Until hot reload covers function handlers, a change to the file they are written in needs a restart."
- [ ] **Step 4: Full regression:** `make -j4 t1 test_compiler test_chronicle Columba && ./t1 && ./test_compiler && ./test_chronicle`.
- [ ] **Step 5: Commit** "Columba: saving a program file reloads it and keeps its state; F5 restarts".
