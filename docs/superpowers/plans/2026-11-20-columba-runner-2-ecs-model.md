# Columba Runner, Phase 2 (the ECS model, finished) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Script-built systems are as complete as C++ ones. A handler can be a function written in the script. A handler that sends an event to its own system keeps its `sysData` writes. `ownComponent` takes defaults. A system's `sysData` is saved and loaded. Collision handlers can be registered from a script.

**Architecture:** A function handler does not run in the VM that declared it. At `build()`, the function's position (the line and column of its `fun` keyword, recorded by the compiler) becomes a key. The ScriptRegistry then compiles a **hook program** for that key: the declaring file is parsed again, every top-level statement except `import`, `fun`, `class` and `const` is dropped, and a call to the handler is appended. The hook program runs like any hook file, in the system's isolated hook VM, with the usual globals (`sys`, `sysData`, `deltaTime`, `event`). The other parts are local fixes in `system.cpp`, `system.h`, `componentregistry.h` and the `ecs` module.

**Tech Stack:** C++17, PgScript VM and AST front end (`/src/Engine/Compiler`, `/src/Engine/Interpreter`), googletest (`t1`).

**Spec:** `/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md`, section 2 ("Systems: the ECS model, finished, plus handler functions") and phase 2 of "Phases". The phase 1 plan is `/docs/superpowers/plans/2026-11-20-columba-runner-1-binary.md`.

**Departures from the spec (my calls, check them):**
- **A system saves its `sysData`; entities are saved by the scene system.** The engine persists entities through scenes: every entity with a `SceneElement` is written with all its components. A StandardComponent (`Square`, `Velocity`) is written under the type name `StandardComponent`, but loading looks it up by its own name, so it never comes back. Task 4 fixes that. Whether a script gets a way to mark and save its own entities is still open with the author.
- **Load order (the author's call, 2026-11-20):** `onInit` runs first, then the saved `sysData` is loaded over what it set, then the system's `onLoad` hook runs, but only when saved data was found.
- **Function handlers don't hot-reload in phase 2.** Hook files still reload as before. Editing `main.pg` while the program runs needs a restart until phase 3 (spec section 4).
- **The `sysData` bug is fixed by writing back only the keys a hook changed.** The spec leaves the choice of fix to the builder. A nested handler's writes then survive the outer hook's write-back.
- **Collision API:** `onCollision(compA, compB, handler)`. `ent1` always holds `compA`, and `ent2` holds `compB`.
- **Turning saving off:** `.noSave()` on the builder.

## Global Constraints

- Work on the `Chronicle` branch in `/home/corse/Documents/PgEngine`. Parallel sessions share the tree: no `git stash`, no whole-file rewrites of shared files, and commit only the files a task touches (`git commit -- <paths>`).
- Builds run in `/release` with `make -j4 <target>` (the author allowed `-j4`). After a configure step fails, run `cmake .` in `/release` before trusting `t1`: a failed configure leaves t1 with 0 tests.
- `test_compiler`, `t1` and `test_chronicle` keep passing. The VM's benchmark numbers don't regress: the AST transform is unset (one null check) for every ordinary compile.
- A function handler is isolated exactly like a hook file:
  - It runs in the system's hook VM, not in the declaring VM.
  - It sees the same globals a hook file sees, every module, and the declaring file's top-level functions, `const`s and imports.
  - It doesn't see that file's variables. Reading or writing one is an error at `.build()`, telling the user to share through a component, or through `sysData` inside a system.
  - A function that captures a local is refused the same way.
- Function handlers are an engine feature, not runner-only: any host whose script calls `createSystem` gets them.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- **Two lambdas on one line, or a lambda nested inside another lambda:** each handler must run its own code, so the lookup goes by line and column, not by line alone. Test in Task 6 (`two_lambdas_on_one_line_are_told_apart`).
- **A handler declared in an imported file:** the hook program must be built from that file, not from `main.pg`, and its imports resolve from that file's folder. Test in Task 6 (`a_handler_from_an_imported_file_uses_that_file`).
- **A named top-level function passed as a handler (`onDelta(move)`):** it must work like a lambda, and one that reads a top-level variable must be refused the same way. Test in Task 7 (`a_named_function_is_a_handler`).
- **A handler whose body declares a local with the same name as a top-level variable** (`var score = 1` inside the lambda, `var score = 0` at top level): it must not be refused, and the local wins. Test in Task 6 (`a_local_with_a_top_level_name_is_allowed`).
- **The same function given to two systems, or twice to one system:** it compiles once (same key), each system runs it with its own `sysData`, and neither breaks the other. Test in Task 7 (`one_function_for_two_systems`).

---

## File Structure

| File | Responsibility |
|---|---|
| Modify `/src/Engine/ECS/system.cpp` | `sysData` written back by changed keys; hook keys loaded through the registry; save wiring |
| Modify `/src/Engine/ECS/system.h` | `StandardSystemImpl` saves and loads `systemData`; `noSave` |
| Modify `/src/Engine/ECS/componentregistry.h:1099-1116` | A component default never overwrites an explicit value |
| Modify `/src/Engine/ECS/ecsnativemodule.h` | Builder: defaults, `noSave`, function handlers; `onCollision` |
| Modify `/src/Engine/Compiler/chunk.h:543-559` | `ObjFunction::sourceLine`, `sourceColumn` |
| Modify `/src/Engine/Compiler/ast/ast_compiler.cpp` | Records the source position; applies `vm->astTransform` |
| Modify `/src/Engine/Compiler/vm.h`, `vm_core.cpp` | `astTransform` member; `compileToBytecode` |
| Create `/src/Engine/ECS/functionhook.h`, `.cpp` | `FunctionHookRef`, reading one from a value, building the hook program |
| Modify `/src/Engine/ECS/scriptregistry.h`, `.cpp` | `loadFunction`; `load` resolves keys already registered |
| Modify `/src/Engine/2D/collisionsystem.h:376-443` | `CollisionHandleScript` from a handle, with ordered entities |
| Modify `/examples/Columba/main.cpp` | Creates the program's `save/` folder |
| Create `/examples/Columba/samples/inline/main.pg` | Sample: a whole program in one file with lambdas |
| Modify `/examples/Columba/README.md` | Function handlers, defaults, saving, collisions |
| Create `/test/standardsystem.cc`, `/test/functionhook.cc` | `t1` tests (add both to the t1 list in `/CMakeLists.txt`) |

Test helper used by Tasks 1, 2, 3, 6 and 7, put at the top of `/test/standardsystem.cc`:
- a temp folder per test (`fs::temp_directory_path() / ("pg_standardsystem_" + name)`), as in `/test/scriptregistry.cc`;
- `writeScript(folder, name, text) -> std::string path`;
- a frame step: `ecs.sendEvent(TickEvent{16.0f}); ecs.executeOnce();`;
- a VM on the heap, set up with `ecs.setupVm`, to run builder scripts.

---

### Task 1: A hook's `sysData` is written back by its changes only

**Files:**
- Modify: `/src/Engine/ECS/system.cpp:31-99` (`pushSysData`, `pullSysData`, `interpretWithSysData`) and `runHook` (:127-184)
- Create: `/test/standardsystem.cc` (with the helper above); add it to t1 in `/CMakeLists.txt`

**Interfaces:**
- Produces:
  - `pushSysData` returns the `ElementMap` it pushed (the snapshot).
  - `pullSysData(sys, vm, result, const ElementMap& snapshot)` writes a key back only when it is new or its value differs from the snapshot (compare with `ElementType`'s `operator==`).
  - The snapshot lives on the stack of each run, so a nested run has its own.

- [ ] **Step 1: Write the failing test `standard_system_test.nested_event_writes_survive`.**
  - Files:
    - `init.pg`: `sysData.count = 0` then `sendEvent("Fill")`.
    - `fill.pg`: `sysData.count = 50`.
  - Build the system with the script builder from a VM: `createSystem("Filler").onInit("<init>").onEvent("Fill", "<fill>").build()`, using absolute paths.
  - The init runs inside `build()`, while the ECS is not running, so `Fill` runs nested inside it.
  - Assert that the system's data has `count == 50`. Reach the system data through the `__systemImpl` custom pointer, or keep the `StandardSystemImpl*` from `ecs.getSystem` by name, whichever the ECS offers.
- [ ] **Step 2: Run it.** `cd /release && make -j4 t1 && ./t1 --gtest_filter='standard_system_test.*'`. Expected: FAIL with `count` 0.
- [ ] **Step 3: Implement** the snapshot write-back in all three places: `interpretWithSysData`, the busy fallback and the persistent hook path in `runHook`.
- [ ] **Step 4: Run** the filter, then the full `./t1`. Expected: PASS, nothing else changes.
- [ ] **Step 5: Commit** `system.cpp`, `test/standardsystem.cc` and `CMakeLists.txt`: "ECS: a hook writes back only the sysData it changed".

---

### Task 2: `ownComponent` defaults from script, and an explicit value wins

**Files:**
- Modify: `/src/Engine/ECS/ecsnativemodule.h` (`ownComponent` :146-172, `build` :324-407)
- Modify: `/src/Engine/ECS/componentregistry.h:1099-1116` (`Own<StandardComponent>::internalCreateComponent`)
- Test: `/test/standardsystem.cc`

**Interfaces:**
- Produces:
  - Script `ownComponent(name, key1, value1, key2, value2, ...)`. Values are int, float, string or bool, and an odd count is an error.
  - The builder stores the pairs and `build()` passes them as `defaultComponentValues`.
  - When a default and an explicitly passed value name the same key, the explicit value stays.

- [ ] **Step 1: Write the failing tests:**
  - `standard_system_test.script_defaults_fill_missing_keys`: `createSystem("Movers").ownComponent("Velocity", "vx", 5, "vy", 2.5).build()`, then `e.attachComp("Velocity")`. The component has `vx == 5` and `vy == 2.5`.
  - `standard_system_test.an_explicit_value_beats_the_default`: same system, `e.attachComp("Velocity", "vx", 9)` gives `vx == 9` and `vy == 2.5`.
- [ ] **Step 2: Run them.** Expected: both FAIL. The first has no keys; the second currently gets `vx == 5`, or no `vy`.
- [ ] **Step 3: Implement** both changes.
- [ ] **Step 4: Run** the filter and the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "ECS: script systems take component defaults; an attached value beats its default".

---

### Task 3: Script systems save and load their `sysData`; `onLoad`

**Files:**
- Modify: `/src/Engine/ECS/system.h` (`StandardSystemImpl::save` :352, `load` :369, the `saveLoadEnabled` flag, a load hook beside the others)
- Modify: `/src/Engine/ECS/system.cpp` (`addToRegistry` :187, `removeFromRegistry`)
- Modify: `/src/Engine/ECS/ecsnativemodule.h`:
  - `build` passes `saveLoadEnabled = true` unless `noSave()` was called;
  - new builder methods `noSave()` and `onLoad(path)`. Task 7 extends `onLoad` to functions, like the other hooks.
- Modify: `/examples/Columba/main.cpp` (create `save/` in the program folder after changing directory, with `std::filesystem::create_directories`)
- Test: `/test/standardsystem.cc`

**Interfaces:**
- Produces:
  - When `saveLoadEnabled` is set, `addToRegistry` does what `registerOneComponent(..., tag<SaveSys>)` does (`/src/Engine/ECS/system.h:554-585`), in this order:
    1. the init hook runs;
    2. `registry->loadSystem(...)` puts the saved entries into `systemData`, over what init set;
    3. only if something was loaded, the `onLoad` hook runs. It is a hook like the others, with `sys` and `sysData`.
    4. `registerSystemSaveSystem`.
  - `removeFromRegistry` saves and unregisters, as `unregisterOneComponent(..., tag<SaveSys>)` does.
  - With no C++ save or load callbacks, `save` writes every `systemData` entry and `load` puts every saved entry into `systemData`. When the callbacks exist, they keep their current behaviour.
  - C++ systems are unchanged, because their `saveLoadEnabled` defaults to false.

- [ ] **Step 1: Write the failing tests:**
  - `standard_system_test.sysdata_survives_a_rebuild`:
    - `init.pg`: `sysData.count = 0` and `sysData.loaded = false`.
    - `add.pg`, for event `Add`: `sysData.count = sysData.count + 7`.
    - `load.pg`: `sysData.loaded = true`.
    - Build `createSystem("Keeper").onInit(init).onEvent("Add", add).onLoad(load).build()`, send `Add` and step once. Check `count == 7` and `loaded == false`, since nothing was saved yet.
    - Delete the system (`ecs.deleteSystem(id)`) and build the same script again. Check `count == 7` (init set 0, the load put 7 back) and `loaded == true`.
  - `standard_system_test.no_save_starts_fresh`: the same with `.noSave()` gives `count == 0` and `loaded == false` after the rebuild.
- [ ] **Step 2: Run them.** Expected: both FAIL, because `onLoad` is not a builder method yet.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, the full `./t1`, then `make -j4 test_chronicle && ./test_chronicle`. Expected: all pass.
- [ ] **Step 5: Run the runner check.** Build `Columba`, run the hooks sample with `--quit-after 2`, and check there is no `Couldn't open file 'save/...` warning in its output.
- [ ] **Step 6: Commit** "ECS: script systems save their sysData; onLoad, noSave()".

---

### Task 4: A StandardComponent comes back with its saved entity

**Files:**
- Modify: `/src/Engine/ECS/componentregistry.cpp:62-95` (`serialize(Archive&, const StandardComponent&)`)
- Test: `/test/standardsystem.cc`

**Interfaces:**
- Produces:
  - A StandardComponent is serialized under its own `typeName` (`archive.startSerialization(value.typeName)`). `ComponentRegistry::deserializeComponentToEntity` (`/src/Engine/ECS/componentregistry.h:439-455`) then finds the deserializer registered under that name; it is registered when a system owns the component.
  - Its `properties` round-trip as today.
  - A save written before this change (object type `StandardComponent`) still logs "Couldn't deserialize comp" and loads nothing, as now. Those saves never loaded.

- [ ] **Step 1: Write the failing test `standard_system_test.a_standard_component_comes_back_with_its_entity`.**
  - A script system owns `Square`, and an entity gets `attachComp("Square", "vx", 5, "tag", "red")`.
  - Write that entity's components into an in-memory archive with the registry's serialize callbacks, as the scene save writes `instancedEntities` (`/src/Engine/Scene/scenemanager.cpp:277-299`).
  - Read the archive back as an `UnserializedObject`, create a new entity, and call `ecs.deserializeComponent(newEntity, child)` for each class child, as `/src/Engine/Scene/scenemanager.cpp:571-584` does.
  - The new entity has `Square` with `vx == 5` and `tag == "red"`.
- [ ] **Step 2: Run it.** Expected: FAIL. The new entity has no `Square`, and the log reads "Couldn't deserialize comp: StandardComponent".
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, the full `./t1` and `./test_chronicle`. Expected: all pass.
- [ ] **Step 5: Commit** "ECS: a StandardComponent is saved under its own name and comes back with its entity".

---

### Task 5: The compiler records where a function starts; an AST transform; bytecode to memory

**Files:**
- Modify: `/src/Engine/Compiler/chunk.h:543-559` (`ObjFunction`)
- Modify: `/src/Engine/Compiler/ast/ast_compiler.cpp`:
  - `compile` (:53-89): apply the transform right after `parser.parse()`, before the AST passes;
  - `visit(AnonymousFunction*)` (:781) and the function-declaration visit: set the position.
- Modify: `/src/Engine/Compiler/vm.h`, `/src/Engine/Compiler/vm_core.cpp` (next to `interpret`, :195-330)
- Create: `/test/functionhook.cc` (add it to t1)

**Interfaces:**
- Produces:
  - `int ObjFunction::sourceLine = 0, sourceColumn = 0;`
    - For an anonymous function: the line and column of its `fun` token.
    - For a declared function: the line and column of its name token.
    - 0 when unknown (the Pratt front end, or bytecode).
    - Not serialized.
  - `std::function<bool(std::queue<StatementPtr>& statements, std::string& error)> VM::astTransform;` Empty by default. When set, `AstCompiler::compile` calls it on the parsed top-level statements. A `false` return is a compile error, logged with `error`.
  - `bool VM::compileToBytecode(const std::queue<Token>& tokens, std::vector<char>& out);` Compiles like `interpret(tokens, true, path)`, including the bytecode passes, but serializes the script function's chunk into `out` through `ChunkSerializer::serialize(const Chunk&, std::ostream&, VM*)` (`/src/Engine/Compiler/chunk_serializer.h:41`). It returns false on a compile error.

- [ ] **Step 1: Write the failing tests** in `/test/functionhook.cc`:
  - `function_source_test.an_anonymous_function_knows_its_fun_token`:
    - Run `"var f = 0\nf = fun() {\n    return 1\n}\n"` on a VM set up by an ECS.
    - Read global `f` and check it is a closure.
    - `sourceLine == 2` and `sourceColumn == 5`.
  - `function_source_test.a_declared_function_knows_its_name_token`: `"fun move() {\n}\nvar g = move\n"`. `g`'s function has `sourceLine == 1` and `sourceColumn == 5`.
  - `function_source_test.the_transform_sees_and_changes_the_program`:
    - The transform drops every statement but the last.
    - Script `"var a = 1\nvar b = 2\n"`.
    - After running, `a` is not a defined global and `b == 2`.
  - `function_source_test.bytecode_in_memory_runs`:
    - `compileToBytecode` of the tokens of `"var c = 40 + 2\n"`.
    - `out` is non-empty.
    - `prepareCachedFunction(out, "mem")` then `runPreparedFunction` on a second VM gives `c == 42`.
- [ ] **Step 2: Run them.** Expected: build failure (new members missing).
- [ ] **Step 3: Implement.** Check the lexer's column for `f = fun` against the test: column 5 assumes 1-based columns.
- [ ] **Step 4: Run** the filter, the full `./t1`, then `make -j4 test_compiler && ./test_compiler`. Expected: all pass.
- [ ] **Step 5: Commit** "PgScript: a function knows where it starts; an AST transform hook; bytecode to memory".

---

### Task 6: Hook programs for function handlers

**Files:**
- Create: `/src/Engine/ECS/functionhook.h`, `/src/Engine/ECS/functionhook.cpp` (add to `ENGINESOURCE` and `MINIMAL_ENGINESOURCE` in `/CMakeLists.txt`)
- Modify: `/src/Engine/ECS/scriptregistry.h`, `.cpp`
- Test: `/test/functionhook.cc`

**Interfaces:**
- Consumes: Task 5 (`sourceLine`, `sourceColumn`, `astTransform`, `compileToBytecode`).
- Produces (namespace `pg`):
  ```cpp
  struct FunctionHookRef
  {
      std::string file;      // the declaring file (ObjFunction::sourceFile), absolute or as compiled
      int line = 0;
      int column = 0;
      std::string name;      // the declared name, or "" for an anonymous function
  };
  ```
  - `std::optional<FunctionHookRef> functionHookRef(VM* vm, Value value, std::string& error);`
    - Accepts a closure with no upvalues, compiled from source (non-empty `sourceFile`, `sourceLine > 0`).
    - `error` names the problem, for example: `a handler function cannot capture the local 'x' of the function around it`, or `a handler function must be compiled from a .pg file`.
  - `std::string functionHookKey(const FunctionHookRef& ref);` returns `"<file>#<line>:<column>"`.
  - `bool buildHookProgram(std::queue<StatementPtr>& statements, const FunctionHookRef& ref, std::string& error);` This is the AST transform:
    1. Keep the top-level `ImportStatement`, `FunctionStatement` and `ClassStatement`, and `VariableStatement`s that are `const`. Drop every other top-level statement.
    2. Find the handler. A named handler is the top-level `FunctionStatement` whose name token is at `line:column`. An anonymous one is the `AnonymousFunction` expression whose `fun` token is at `line:column`; search every dropped and kept statement, nested expressions included.
    3. Refuse when the handler's body reads or assigns a name that is a top-level non-`const` `var` of the file and is not declared in the handler (a parameter or a `var` anywhere in its body). The error is: `the function given to <hook> uses '<name>', a variable of <file>: share it through a component, or sysData inside a system`.
    4. Append one statement that calls the handler with no arguments. For a named handler that is a call of the name; for an anonymous one, a call whose callee is the `AnonymousFunction` node.
  - `std::shared_ptr<ScriptHandle> ScriptRegistry::loadFunction(const FunctionHookRef& ref, StandardSystemImpl* sysCtx, std::string& error);`
    - If the key is already registered, return its handle.
    - Otherwise compile:
      - read `ref.file`;
      - lex it;
      - use a compiler VM set up like `compile()` (`setupVm`, plus `sys` when `sysCtx`);
      - set `currentFileName = ref.file`;
      - set `astTransform` to `buildHookProgram` bound to `ref`;
      - call `compileToBytecode`.
    - Store an entry under the key that `pollForChanges` skips. Function handlers don't reload in phase 2.
  - `ScriptRegistry::load(path, ctx)` first returns an entry already registered under `path`, before it looks at the extension. A system can then name a function hook by its key, like a file.

- [ ] **Step 1: Write the failing tests** in `/test/functionhook.cc`. Each writes a `main.pg` into a temp folder. Compile it on a VM with `interpretFromFile`, so `sourceFile` is set; read the handler value from a global; call `functionHookRef`, then `ecs.scripts().loadFunction`; run the handle with `prepareCachedFunction` and `runPreparedFunction` on a fresh `setupVm` VM on which the test first defines the global `result` (`defineGlobal("result", 0)`); then read that VM's globals.
  - `hook_program_test.sees_functions_consts_and_imports`:
    - `main.pg`:
      ```
      import "math"
      const K = 3
      fun twice(x) { return x * 2 }
      var h = fun() { result = twice(K) + floor(1.5) }
      ```
    - The hook VM has `result == 7`.
  - `hook_program_test.top_level_statements_do_not_run`: `main.pg` also has `var marker = 1` and `print("main ran")`. After running the hook, the hook VM has no global `marker`.
  - `hook_program_test.a_top_level_variable_is_refused`:
    - `var score = 0`
    - `var h = fun() { score = score + 1 }`
    - `loadFunction` returns null, and `error` contains `'score'` and `sysData`.
  - `hook_program_test.a_local_with_a_top_level_name_is_allowed`:
    - `var score = 0`
    - `var h = fun() { var score = 5; result = score }`
    - Loads, and `result == 5`.
  - `hook_program_test.a_captured_local_is_refused`:
    - `fun make() { var n = 1; return fun() { result = n } }`
    - `var h = make()`
    - `functionHookRef` returns nullopt, and `error` contains `capture`.
  - `hook_program_test.two_lambdas_on_one_line_are_told_apart`:
    - `var a = fun() { result = 1 }; var b = fun() { result = 2 }`
    - Hooks from `a` and from `b` give 1 and 2.
  - `hook_program_test.a_handler_from_an_imported_file_uses_that_file`:
    - `lib/tools.pg` has `const L = 9` and `var hook = fun() { result = L }`.
    - `main.pg` has `import "lib/tools"`; read the imported module's `hook`, as the module system exposes it.
    - The hook gives `result == 9`.
- [ ] **Step 2: Run them.** Expected: build failure (`functionhook.h` missing).
- [ ] **Step 3: Implement.** The `AnonymousFunction` search and the name collection need a walk over every expression and statement kind. Write a `Visitor` subclass (the base AstCompiler uses) that visits children, rather than a switch in `buildHookProgram`.
- [ ] **Step 4: Run** the filter and the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "ECS: a script function becomes a hook program of its own".

---

### Task 7: The builder takes functions

**Files:**
- Modify: `/src/Engine/ECS/ecsnativemodule.h`. The six hook methods (the five at :175-321 and `onLoad` from Task 3) accept a string or a function. `build` :324-407 turns each function into its key.
- Test: `/test/standardsystem.cc`

**Interfaces:**
- Consumes: Task 6 (`functionHookRef`, `functionHookKey`, `loadFunction`, `load` resolving keys).
- Produces: `onInit`, `onExecute`, `onDelta`, `onLoad`, `onEvent(evt, h)` and `onProcessEvent(evt, h)` take `h` as a path string or a function. Each method checks a function at once with `functionHookRef`, and throws a runtime error with its message if it fails. It stores the function value in the builder: the hook fields hold either a string or the function.

  `build()` constructs the `StandardSystemImpl` and then, before `registerSystem`, does this for each function hook:
  - call `loadFunction(ref, impl, error)`, and throw on failure, so the script stops at `build()` with the message;
  - put the key where the path would go.

  The init hook is loaded with no context, as files are today.

- [ ] **Step 1: Write the failing tests:**
  - `standard_system_test.function_handlers_run_with_hook_globals`: one script, the whole system inline:
    ```
    import "ecs"
    createSystem("Inline").onInit(fun() { sysData.ticks = 0; sysData.seen = "" })
        .onDelta(fun() { sysData.ticks = sysData.ticks + 1 })
        .onEvent("Ping", fun() { sysData.seen = event.values.who })
        .build()
    ```
    - Run it from a temp `main.pg` with `interpretFromFile`.
    - Then step 3 frames.
    - Then `ecs.sendEvent(StandardEvent("Ping", "who", "me"))` (build the event as the ECS's StandardEvent API allows) and step once.
    - Assert `ticks == 3` and `seen == "me"`.
  - `standard_system_test.a_named_function_is_a_handler`:
    - `fun tick() { if (sysData.n == none) { sysData.n = 0 } sysData.n = sysData.n + 1 }` with `onDelta(tick)`. After 2 frames, `n == 2`.
    - In a second script, `var total = 0` plus `fun bad() { total = 1 }` with `onDelta(bad)`: `build()` fails with an error containing `'total'`.
  - `standard_system_test.one_function_for_two_systems`:
    - `var count = fun() { if (sysData.n == none) { sysData.n = 0 } sysData.n = sysData.n + 1 }`.
    - Systems `A` and `B` both use `onDelta(count)`.
    - After 2 frames, both have `n == 2`.
  - `standard_system_test.a_bad_handler_stops_the_script_at_build`: `onDelta(fun() { score = 1 })` with a top-level `var score = 0`. `interpretFromFile` returns `RUNTIME_ERROR`, and no system named after it is registered.
- [ ] **Step 2: Run them.** Expected: FAIL. The builder throws "expects a string script path".
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, the full `./t1`, `test_compiler` and `test_chronicle`. Expected: all pass.
- [ ] **Step 5: Commit** "PgScript: createSystem takes functions as handlers".

---

### Task 8: Collision handlers from script

**Files:**
- Modify: `/src/Engine/2D/collisionsystem.h:376-443` (`CollisionHandleScript` gets a constructor taking a `std::shared_ptr<ScriptHandle>`; its `tryInvoke` gives `ent1` the entity that passed `filterEnt1`)
- Modify: `/src/Engine/ECS/ecsnativemodule.h` (new module function `onCollision`)
- Test: `/test/standardsystem.cc` (collision setup copied from `/test/collision2d.cc`)

**Interfaces:**
- Consumes: Task 6 (`functionHookRef`, `loadFunction`, with no system context).
- Produces: `onCollision(compA, compB, handler)` in the `ecs` module.
  - `handler` is a path or a function.
  - The handler runs once per contact between an entity holding `compA` and one holding `compB`, with globals `ent1` (the `compA` one) and `ent2`.
  - It throws `collisions are off: the host must enable them (ecs.enableCollision())` when no `CollisionSystem` exists.

- [ ] **Step 1: Write the failing tests:**
  - `standard_system_test.on_collision_runs_a_function_with_ordered_entities`. In the program, two overlapping entities with Position and `Collision`, one holding `Ball` and one holding `Wall`, both owned by a script system. The handler is:
    ```
    onCollision("Ball", "Wall", fun() {
        ent1["Ball"].hit = 1
        ent2["Wall"].hit = 2
    })
    ```
    After the frames needed for a contact, `Ball.hit == 1` and `Wall.hit == 2`.
  - `standard_system_test.on_collision_without_collisions_is_an_error`: on an ECS without collision, `onCollision(...)` gives `RUNTIME_ERROR`.
- [ ] **Step 2: Run them.** Expected: FAIL (`onCollision` undefined).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "PgScript: onCollision registers a collision handler from script".

---

### Task 9: The inline sample and the README

**Files:**
- Create: `/examples/Columba/samples/inline/main.pg`
- Modify: `/examples/Columba/README.md`

**What the sample does.** It is the hooks sample in one file, with lambdas:
- the five squares, moving and bouncing;
- a click adds a square and the pointer;
- Space freezes them;
- a `Square` component with defaults: `ownComponent("Square", "vx", 120.0, "vy", 90.0)`;
- `sysData.clicks`, counted in the click handler and kept across runs by the save;
- a text line (`ui.createText` with the default font) showing it, which the init sets up.

**The README** gains:
- function handlers: what they see and what they don't, and the error they give;
- `ownComponent` defaults;
- saving: what is saved (`sysData`), the order (`onInit`, then the saved values, then `onLoad`), and `noSave()`;
- `onCollision`;
- that editing `main.pg` needs a restart until hot reload covers function handlers.

- [ ] **Step 1: Write the sample and the README.**
- [ ] **Step 2: Run it** from `/tmp` with a relative path and `--quit-after 4`. Expected: exit 0, five coloured squares moving (screenshot), no `[ERROR]` lines beyond the known `not a registered task` and `1280` ones.
- [ ] **Step 3: Check that the click count persists.** Send a click from a scratch copy, as in phase 1: append `sendEvent("OnMouseClick", "x", 400.0, "y", 300.0, "button", "left")` to the copy's `main.pg`. Run the copy twice. Expected: the second run shows a count of 2, read from the log or a screenshot.
- [ ] **Step 4: Run the full regression.** `make -j4 t1 test_compiler test_chronicle && ./t1 && ./test_compiler && ./test_chronicle`. Expected: all pass.
- [ ] **Step 5: Commit** "Columba: the inline sample, a program in one file".
