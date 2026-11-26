# Columba Runner, Phase 3a (the program's API) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A program can do in PgScript what the samples need:
- read the mouse;
- load a font;
- change a text or a colour after it is made;
- build buttons, panels and lists from a table and hear their clicks;
- set the window's title, size and clear colour.

**Architecture:** Each addition is an engine feature reachable from every script VM. Most extend modules that already exist: `input`, `ui`, and the generated component proxies. One new module, `window`, talks to the `Window` through a small request object that the render loop applies, so SDL calls stay on the main thread. Widget trees reuse the YAML prefab loader's table-to-`NodeSpec` conversion and the engine's prefab factories, plus a new `Button` kind that reports clicks as a StandardEvent.

**Tech Stack:** C++17, SDL2, PgScript native modules, googletest (`t1`), PgScript generator (`/tools/component_generator.pg`).

**Spec:** `/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md`, section 3 ("Additions needed by the samples") and phase 3. Phase 3 is split in three plans:
- 3a, the API (this plan);
- 3b, hot reload that keeps the state (spec section 4);
- 3c, the three samples (spec section 5).

Each is its own plan, in that order, because the samples drive and check the API.

**Departures from the spec (my calls, check them):**
- **Text changes go through the component proxies** (`label["TTFText"].text = ...`, `.colors`, `label["PositionComponent"].x`), which already work. The commented-out `updateText`/`setTextColor`/`setTextPosition` stay commented. One way to do it, the way every component works. Task 2 fixes the proxy colour bug that stopped this.
- **The wheel stays an event.** Scripts already get `OnSDLMouseWheel` with `x`/`y`. There is no `input.wheel()` poll: the Input has no wheel state, and its per-frame reset runs on the render thread, not the ECS one.
- **A font can only be loaded before the program runs** (in `main.pg`), like a shader: building its atlas uploads a texture.

## Global Constraints

- Work on the `Chronicle` branch in `/home/corse/Documents/PgEngine`. Parallel sessions share the tree: no `git stash`, no whole-file rewrites of shared files, and commit only the files a task touches (`git commit -- <paths>`).
- Builds run in `/release` with `make -j4 <target>`. After a configure step fails, run `cmake .` before trusting `t1`. The test bench reads copies of its scripts made at link time: after editing only a `.pg` test script, copy it to `/release/test/pgcompiler/scripts/`.
- `t1`, `test_compiler` and `test_chronicle` keep passing, and existing games keep their behaviour.
- Everything added is reachable from every script VM, through `registerScriptModules` (`/src/Engine/Init/scriptmodules.cpp`) or `EntitySystem::setupVm`. It is never runner-only, except where a host must create a system (the factory registry, `TTFTextSystem`).
- No SDL or GL call from an ECS worker thread. A hook runs on one.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- **A button clicked while another widget lies on top of it, or the click landing on a text inside the button:** one event, from the topmost clickable, and none from what's under it. Test in Task 4 (`a_click_on_a_button_s_text_is_the_button_s`).
- **`buildTree` given a malformed table** (an unknown kind, a missing `kind`, a child that isn't a table): the script gets the loader's error list as a runtime error that names the path (`children[2]`). It must not crash or leave a half-built tree on screen. Test in Task 4 (`a_bad_tree_is_an_error_naming_the_node`).
- **`window.setSize` or `setTitle` called from a hook,** on a worker thread: applied by the next frame on the main thread, never from the hook. Test in Task 5 (`requests_wait_for_the_frame`).
- **A colour given to a proxy as `[r, g, b]` (three values) or as a table, ints or floats:** the same reading as `attachComp`. Test in Task 2 (`proxy_colours_read_ints_and_three_values`).
- **`ui.loadFont` with a missing file, or called from a hook:** a clear runtime error, not a silent text that draws nothing. Test in Task 3 (`a_font_from_a_hook_is_refused` and `a_missing_font_file_is_an_error`).

---

## File Structure

| File | Responsibility |
|---|---|
| Modify `/src/Engine/Helpers/inputmodule_vm.h` | `mousePosition()`, `isMouseDown(button)`, `MOUSE_*` |
| Modify `/tools/component_generator.pg` (proxy setters) + regenerated seed | Proxy `Vector2D/3D/4D` setters read ints and short vectors |
| Modify `/src/Engine/UI/uimodule.h` | `loadFont`, `buildTree`, `find` |
| Modify `/src/Engine/UI/prefabloader.h/.cpp` | `nodeSpecFromTable` exposed |
| Modify `/src/Engine/UI/enginefactories.cpp` | `Button` kind |
| Create `/src/Engine/Systems/windowrequests.h`, `/src/Engine/Systems/windowmodule.h` | The requests object; the `window` module |
| Modify `/src/Engine/window.h/.cpp`, `/src/Engine/Init/scriptmodules.h/.cpp` | Window applies the requests each frame; the module is shared |
| Modify `/examples/Columba/application.cpp` | Creates the prefab factory registry |
| Modify `/examples/Columba/README.md` | Documents all of it |
| Create `/test/programapi.cc` (add to t1) | All tests of this plan |

---

### Task 1: Mouse in the `input` module

**Files:** `/src/Engine/Helpers/inputmodule_vm.h`; test `/test/programapi.cc` (new, in t1).

**Interfaces:**
- Produces, in the `input` module:
  - `mousePosition()` returns a table `{x, y}` (floats, window coordinates, origin top-left) from `Input::getMousePos()`.
  - `isMouseDown(button)` returns true while the button is held (pressed or grabbed).
  - Constants `MOUSE_LEFT = 1`, `MOUSE_MIDDLE = 2`, `MOUSE_RIGHT = 3`, the SDL button numbers.

- [ ] **Step 1: Write the failing tests.** Each uses a heap VM with `addNativeModule("input", InputModuleVM{&input})` on an `Input input`.
  - `program_api_test.mouse_position_is_where_the_mouse_moved`: `input.registerMouseMove({120.0f, 45.0f}, {0, 0})`, then a script `import "input"` / `var p = mousePosition()` / `var x = p.x` / `var y = p.y` gives 120 and 45.
  - `program_api_test.a_held_button_is_down`: `registerMouseInput(1, MOUSEPRESS)` gives `isMouseDown(MOUSE_LEFT) == true` and `isMouseDown(MOUSE_RIGHT) == false`. After `registerMouseInput(1, MOUSERELEASE)` and `updateInput`, it's false.
- [ ] **Step 2: Run** `cd /release && make -j4 t1 && ./t1 --gtest_filter='program_api_test.*'`. Expected: FAIL, the functions are undefined.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "PgScript: the input module reads the mouse".

---

### Task 2: Proxy colours and vectors read like `attachComp`

**Files:** `/tools/component_generator.pg` (the proxy setter branches for `constant::Vector2D/3D/4D`, around :820-860); regenerate the seed with `make SnapshotComponents`; test `/test/programapi.cc`.

**Interfaces:**
- Produces: a generated proxy setter for a `Vector4D` field accepts what `detail::extractVector4DArg` accepts:
  - `[r, g, b]` or `[r, g, b, a]`, ints or floats;
  - `{x, y, z[, w]}`;
  - a missing alpha is 255.

  A `Vector3D`/`Vector2D` setter takes ints or floats. Anything else logs an error and leaves the field unchanged. The setter calls `detail::extractVector4DArg`, and gains small `Vector3D`/`Vector2D` siblings in `/src/Engine/Compiler/componentattach.h` if none exist.

- [ ] **Step 1: Write the failing test `program_api_test.proxy_colours_read_ints_and_three_values`.**
  - Setup: an ECS with `PositionComponentSystem` and `Simple2DObjectSystem(&renderer)` (a `MasterRenderer renderer`), as in `/test/scriptattach.cc`.
  - The script makes an entity with Position and `Simple2DObject`, then sets `e["Simple2DObject"].colors = [10, 20, 30]`.
  - `getColors()` is `{10, 20, 30, 255}`.
  - Then `= {x: 1, y: 2, z: 3, w: 4}` gives `{1, 2, 3, 4}`.
- [ ] **Step 2: Run it.** Expected: FAIL, garbage or wrong values from `AS_DOUBLE` on ints.
- [ ] **Step 3: Implement** in the generator, then `make -j4 t1`, which regenerates.
- [ ] **Step 4: Run** the filter and the full `./t1`. Then `make SnapshotComponents` and check that the seed diff only touches proxy setters of vector fields.
- [ ] **Step 5: Commit** "PgScript: a component proxy reads a colour as attachComp does".

---

### Task 3: `ui.loadFont`

**Files:** `/src/Engine/UI/uimodule.h`; test `/test/programapi.cc`.

**Interfaces:**
- Produces: `loadFont(path, name, [size = 48])` in the `ui` module.
  - It registers the font with the ECS's `TTFTextSystem` (`registerFont(path, name, size)`), so `createText(name, ...)` and `TTFText` `fontPath = name` draw with it.
  - It is a runtime error when:
    - there is no `TTFTextSystem` (`ui.loadFont: no text system: the host must create a TTFTextSystem`);
    - the ECS is running, i.e. it was called from a system (`ui.loadFont loads at once: call it in main.pg, before the program runs`);
    - the file does not exist (`ui.loadFont: cannot open <path>`).

- [ ] **Step 1: Write the failing tests.**
  - `program_api_test.a_missing_font_file_is_an_error`: an ECS with a `TTFTextSystem(&renderer)`; `loadFont("nope.ttf", "x")` gives `RUNTIME_ERROR`.
  - `program_api_test.a_font_from_a_hook_is_refused`: a script system with an `onDelta` hook file that calls `loadFont(<an existing .ttf>, "x")`, then one `step()`. `executeOnce` marks the ECS running, as the game loop does, so the hook's call is refused: `hasFont("x")` is false.
  - `program_api_test.a_font_loads_before_the_program_runs`: the test font `testdeps/fonts/...` (pick an existing `.ttf` there), loaded from a script run outside the ECS loop, is registered under its name. Check through the system's font map accessor, adding a `bool hasFont(const std::string&) const` to `TTFTextSystem` if none exists. If building the atlas needs a GL context the test doesn't have, skip this third test and note it in the ledger.
- [ ] **Step 2: Run them.** Expected: FAIL, `loadFont` undefined.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`.
- [ ] **Step 5: Commit** "PgScript: ui.loadFont".

---

### Task 4: Widget trees from a table, a `Button` kind, `ui.find`

**Files:**
- `/src/Engine/UI/prefabloader.h/.cpp`: expose the table conversion that `Loader::node` already does;
- `/src/Engine/UI/enginefactories.cpp`: the `Button` kind;
- `/src/Engine/UI/uimodule.h`: `buildTree`, `find`;
- `/examples/Columba/application.cpp`: create `PrefabFactoryRegistry` and call `registerEnginePrefabFactories` in setup, as `/examples/Chronicle/application.cpp:157-158` does;
- test `/test/programapi.cc`.

**Interfaces:**
- Produces:
  - `bool nodeSpecFromTable(VM* vm, Value table, NodeSpec& out, std::vector<std::string>& errors);` in `prefabloader.h`. It is the same mapping as `loadNodeSpec`, minus the YAML step.
  - `ui.buildTree(table)` returns the root's entity table.
    - It is a runtime error when there is no `PrefabFactoryRegistry` (`ui.buildTree: the host must create the prefab factories`), or when `nodeSpecFromTable` reports errors. The message joins the loader's errors, each naming its path. Nothing is built then.
  - `ui.find(root, name)` returns the entity table of the named node's leaf (`Prefab::findEntity`), or `none`.
  - Engine kind `Button`:
    - props: `width` (120), `height` (36), `text` (""), `font` (""), `scale` (1), `r`, `g`, `b`, `a` (backdrop, default 60, 60, 80, 255), `textR`, `textG`, `textB`, `textA` (255s), `z` (100), `viewport`, `event` (default `"OnButton"`);
    - a `RoundedRect2DObject` backdrop with the label centred over it, built like `TitleBar`;
    - a click sends `StandardEvent(event, "name", <the node's name>)` via `MouseLeftClickComponent(makeCallable<StandardEvent>(...))`;
    - a script hears it with `onEvent("OnButton", fun() { if (event.values.name == "save") {...} })`.

- [ ] **Step 1: Write the failing tests.** The setup is an ECS with the UI and render systems a tree needs (Position, Simple2D, RoundedRect, Texture2D, TTFText on a `MasterRenderer`, `PrefabSystem`, `LayoutSystem`), plus `PrefabFactoryRegistry` with the engine factories. Follow `/test/prefabtree.cc`'s fixture.
  - `program_api_test.a_tree_from_a_table`: a script builds
    ```
    {kind: "Panel", name: "palette", x: 20, y: 30, width: 200, height: 120,
     children: [{kind: "Button", name: "save", text: "Save"},
                {kind: "Text", name: "title", text: "Tiles"}]}
    ```
    Then `ui.find(root, "title")["TTFText"].text` is `"Tiles"`, and `ui.find(root, "save")` is not `none`.
  - `program_api_test.a_button_click_is_an_event`: the same tree; a script system with `onEvent("OnButton", ...)` records `event.values.name` into its `sysData`. Send `OnMouseClick`-producing input at the button's centre: register a mouse press at the computed position on the `Input` the `MouseClickSystem` uses, then step. Expected: `sysData.clicked == "save"`.
  - `program_api_test.a_click_on_a_button_s_text_is_the_button_s`: a click on the label's position gives exactly one `OnButton` with `name == "save"`. Count them in `sysData`.
  - `program_api_test.a_bad_tree_is_an_error_naming_the_node`: `children: [{kind: "Panel"}, {kind: "Nope"}, 5]` gives `RUNTIME_ERROR`, and the logged message contains `children[2]`.

    Read the message from the VM's last error if it has one; otherwise capture it with a `MockLogger` that keeps messages, as other tests do. No entities with a `Prefab` component are left.
- [ ] **Step 2: Run them.** Expected: FAIL, the functions are undefined.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, the full `./t1` and `./test_chronicle` (Chronicle builds trees through the same loader).
- [ ] **Step 5: Commit** "PgScript: widget trees from a table, a Button kind, ui.find".

---

### Task 5: The `window` module

**Files:**
- Create `/src/Engine/Systems/windowrequests.h`: the request object, header-only;
- Create `/src/Engine/Systems/windowmodule.h`: the native module;
- Modify `/src/Engine/window.h/.cpp`:
  - the `Window` owns a `WindowRequests`;
  - `render()` applies it before drawing: `SDL_SetWindowTitle`; `SDL_SetWindowSize` then `resize`; `glClearColor` from the stored colour instead of the constant at `window.cpp:633`;
- Modify `/src/Engine/Init/scriptmodules.h/.cpp`: register `window`; `registerScriptModules` gains a `WindowRequests*` parameter, passed from `initEngine`;
- test `/test/programapi.cc`.

**Interfaces:**
- Produces:
  ```cpp
  struct WindowRequests   // thread safe: scripts set from any thread, the render loop takes
  {
      void setTitle(const std::string& title);
      void setSize(int width, int height);
      void setClearColor(float r, float g, float b);   // 0..255, kept as 0..1
      std::optional<std::string> takeTitle();
      std::optional<std::pair<int, int>> takeSize();
      std::array<float, 3> clearColor() const;          // 0..1 for glClearColor, default {0.0513f, 0.0501f, 0.123f} (today's)
      void setCurrentSize(int width, int height);       // the window tells its size after each resize
      std::pair<int, int> currentSize() const;
  };
  ```
  The `window` module has `setTitle(text)`, `setSize(width, height)`, `setClearColor(r, g, b)` and `size()`, which returns `{width, height}`.

- [ ] **Step 1: Write the failing tests.**
  - `program_api_test.requests_wait_for_the_frame`:
    - a `WindowRequests` and a VM with `WindowModule{&requests}`;
    - the script calls `setTitle("Tiles")`, `setSize(800, 600)` and `setClearColor(10, 20, 30)`;
    - then `takeTitle() == "Tiles"`, `takeSize() == {800, 600}` and `clearColor() == {10/255, 20/255, 30/255}` (float comparisons);
    - a second `takeTitle()` is empty.
  - `program_api_test.size_is_what_the_window_said`: `requests.setCurrentSize(1280, 720)` gives `size().width == 1280` and `size().height == 720`.
- [ ] **Step 2: Run them.** Expected: build failure (headers missing).
- [ ] **Step 3: Implement**, including the `Window` side. `Window` calls `setCurrentSize` in `resize()`.
- [ ] **Step 4: Run** the filter and the full `./t1`. Then build `Columba` and `BlockBreaker`: BlockBreaker's background colour is unchanged (screenshot).
- [ ] **Step 5: Commit** "PgScript: the window module (title, size, clear colour)".

---

### Task 6: The runner and the README

**Files:** `/examples/Columba/README.md`; `/examples/Columba/samples/hooks/scripts/move.pg`, which now reads `size()` instead of the fixed 1280×720 (a deferred minor of phase 1).

- [ ] **Step 1: README sections.** Mouse (with the `OnSDLMouseWheel` event); fonts; changing a text or colour through the proxy; widget trees (the table shape, the kinds `Panel`, `Text`, `Shape2D`, `Texture`, `TitleBar`, `Button`, `Layout:Vertical`/`Layout:Horizontal`, `name`, `ui.find`, the `OnButton` event); the `window` module.
- [ ] **Step 2: Run the hooks sample** with `--width 800 --height 600 --quit-after 4`. Expected: the squares bounce inside 800×600 (screenshot).
- [ ] **Step 3: Full regression:** `make -j4 t1 test_compiler test_chronicle Columba && ./t1 && ./test_compiler && ./test_chronicle`.
- [ ] **Step 4: Commit** "Columba: the program API documented; the hooks sample reads the window size".
