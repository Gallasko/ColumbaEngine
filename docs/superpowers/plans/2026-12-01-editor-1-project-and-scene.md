# Editor, Phase 1 (project and scene) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make a scene with sprites in the editor, inside a project folder, and have `columba <folder>` run it and show the same thing.

**Architecture:** One project format (`project.sz`) that the engine reads and writes. The runner applies it at start: window, assets, data components, `main.pg`, `scripts`, then the first scene. The editor's logic lives in a new library with no rendering, `ColumbaEditorCore` (project, history and commands, asset import), which gets its own test binary. The editor window (`ColumbaEngineEditor`) is the existing app, reworked around that core: start screen, editor camera, game frame, grid, one undo history, the Assets panel. Scenes stay the `SceneElementSystem` format, with its bugs fixed.

**Tech Stack:** C++17, SDL2, the engine's serializer (`/src/Engine/serialization.h`), PgScript native modules, googletest (`t1`, a new `test_editor`), tinyfiledialogs.

**Spec:** `/docs/superpowers/specs/2026-11-20-editor-design.md`, phase 1, with sections 1 to 4. The editor has three more plans: phase 2 (components, prefabs, systems, Play), phase 3 (extensions) and phase 4 (ship).

**Departures from the spec (my calls, check them):**
- **Anchor id remapping is not in this phase.** No component serializes an entity reference today: there is no `idRef` writer, and the `idRef` branch in `deserializeData` is dead. v1 scenes hold sprites, shapes and text only (spec section 3, "What is placed"). It comes back when something in a scene refers to another entity.
- **`SceneFile::getType()` returning `"SaveData"` is not a bug.** `"scenedata"` is the object's name in the file and `"SaveData"` is its type, which is how the serializer names every object. Left as it is.
- **Renaming an asset waits for phase 2.** It has to rewrite closed scenes and prefabs, and prefabs come in phase 2. In phase 1 an asset is named when it is imported.
- **Texture and font dropdowns in the inspector wait for phase 2,** with the inspector rework (script components, Collision). In phase 1 you place a sprite by dragging an asset onto the view, and the texture name stays a text field.
- **Editor preferences use the engine's format too** (`~/.config/columba/editor.sz`), like the project file.

## Global Constraints

- Work on the `Chronicle` branch in `/home/corse/Documents/PgEngine`. Parallel sessions share the tree: no `git stash`, no whole-file rewrites of shared files, and commit only the files a task touches (`git commit -- <paths>`).
- Builds run in `/release` with `make -j4 <target>`. After a configure step fails, run `cmake .` before trusting a test binary.
- `t1`, `test_compiler` and `test_chronicle` keep passing. Existing games and samples keep their behaviour.
- What the runner gains is an engine feature any host can use, not runner-only code. Project reading lives in the engine, and the `scene` module goes through `registerScriptModules` (`/src/Engine/Init/scriptmodules.cpp`).
- No SDL or GL call from an ECS worker thread.
- UI is updated in place: panels are resized and refilled. A rebuild is only for a change of layout. Selecting another entity refills the inspector; it does not rebuild it.
- Every path in `project.sz` is relative to the project folder. The editor never changes its own current directory, because it reads its own `res/` from there. It joins project paths onto the project folder.
- Commit messages carry no co-author line (author's decision, 2026-12-01).

## Review Focus

- **A `project.sz` that reads but is wrong** (an asset with no `path`, a kind other than `texture`/`atlas`/`font`, two assets with one name, a size of 0): every problem is listed with its field path. A runner given such a file prints the errors and exits 1; it does not open a half-set-up window. Test in Task 1 (`project_file_test.each_problem_is_named_by_its_path`).
- **Undo after deleting an entity, then an older command on it** (move, then delete, then undo twice): the entity comes back and goes back to where it was. Re-created entities get new ids, so every stored command must follow the new id. Test in Task 6 (`history_test.undo_past_a_delete_follows_the_new_id`).
- **Undo of an asset import:** the copied file and the `project.sz` line both go, and redo puts them back. An import of a file that already sits in `assets/` under that name does not overwrite it. Tests in Task 10 (`asset_import_test.undo_removes_the_file_and_the_entry`, `asset_import_test.a_second_file_of_that_name_gets_a_new_name`).
- **A scene saved by the editor while the editor camera is zoomed and panned:** the file holds the entities' world positions and viewport 0, so `columba` shows the scene at the editor's game frame. Test in Task 8 (`scene_session_test.a_saved_scene_has_world_positions_and_viewport_0`).
- **Opening a project folder that has no `project.sz`, or a `project.sz` that holds no project** (another `.sz` renamed, an empty file): refused with a message naming the file, and the start screen stays. Tests in Task 1 (`project_file_test.a_file_without_a_project_is_one_error`) and Task 8 (`editor_project_test.open_without_project_sz_is_refused`).

---

## File Structure

| File | Responsibility |
|---|---|
| Create `/src/Engine/Project/projectfile.h/.cpp` | `ProjectFile`: read, check and write `project.sz` |
| Create `/src/Engine/Project/projectapply.h/.cpp` | `applyProject`: what a host does with a `ProjectFile` at start |
| Create `/src/Engine/Scene/scenemodule.h` | The `scene` script module |
| Modify `/src/Engine/Compiler/componentattach.cpp` | An unowned component name is an error |
| Modify `/src/Engine/2D/collisionsystem.h/.cpp` | `checkLayers` from script; Collision serializes |
| Modify `/src/Engine/Scene/scenemanager.cpp` | `NameScene` condition |
| Modify `/src/Engine/Init/scriptmodules.cpp` | Registers `scene` |
| Modify `/examples/Columba/runneroptions.*`, `main.cpp`, `application.*`, `README.md` | `columba <folder>`, applying the project |
| Create `/examples/Columba/samples/project/` | A project folder run by the runner check (Task 11) |
| Create `/src/Editor/Core/editorproject.h/.cpp` | Open, create and validate a project; recent projects; preferences |
| Create `/src/Editor/Core/history.h/.cpp`, `/src/Editor/Core/commands.h/.cpp` | The one undo history and every edit as a command |
| Create `/src/Editor/Core/assetimport.h/.cpp` | Import: copy, kind, unique name, `project.sz` entry |
| Create `/src/Editor/Core/scenesession.h/.cpp` | The open scene: path, dirty state, save and load |
| Create `/src/Editor/Core/snapping.h` | Grid snap and the camera's screen-to-world |
| Create `/src/Editor/Gui/startscreen.h/.cpp`, `/src/Editor/Gui/assetpanel.h/.cpp`, `/src/Editor/Gui/sceneview.h/.cpp` | Start screen, Assets panel, scene view (camera, game frame, grid) |
| Modify `/src/application.cpp/.h`, `/src/Editor/Gui/inspector.*`, `/src/Editor/Gui/contextmenu.cpp`, `/src/Editor/Gui/entitylist.cpp`, `/src/Editor/Gui/projectmanager.*` | The app reworked around the core |
| Delete `/src/Editor/Gui/optiontab.*`, `/src/Editor/Gui/componenttab.*` | Dead code (not built, legacy `UiComponent`) |
| Modify `/CMakeLists.txt` | New engine sources, `ColumbaEditorCore`, `test_editor` |
| Create `/test/projectfile.cc` (t1), `/test/editor/*.cc` (test_editor) | Tests |

---

### Task 1: `ProjectFile` in the engine

**Files:** create `/src/Engine/Project/projectfile.h/.cpp` and add them to `ENGINESOURCE` in `/CMakeLists.txt`; test `/test/projectfile.cc` (add to t1).

**Interfaces:**
- Produces:
  ```cpp
  namespace pg {
      enum class AssetKind { Texture, Atlas, Font };
      struct ProjectAsset { std::string name, path, atlas; AssetKind kind; int size = 48; };   // atlas: atlas kind only; size: font only
      struct ProjectComponent { std::string name; ElementMap fields; };                       // int, double, string or bool values
      struct ProjectFile {
          std::string name;
          int width = 1280, height = 720;
          std::string title;                      // empty: the name
          std::array<int, 3> clear{0, 0, 0};
          std::string scene;                      // a file in scenes/ without .sz; empty: no scene
          std::vector<ProjectAsset> assets;
          std::vector<ProjectComponent> components;
          std::vector<std::string> scripts;
      };
      constexpr const char* projectFileName = "project.sz";
      // serialize / deserialize specializations for ProjectFile, ProjectAsset, ProjectComponent (the engine's format;
      // AssetKind is written as "texture", "atlas" or "font"; ProjectFile's object name in the file is "project")
      bool readProjectFile(const std::string& path, ProjectFile& out, std::vector<std::string>& errors);   // read + checkProjectFile
      bool checkProjectFile(const ProjectFile& project, std::vector<std::string>& errors);
      bool saveProjectFile(const std::string& path, const ProjectFile& project, std::string& error);
  }
  ```
- Read and write go through `Serializer` (`setFile`, `serializeObject("project", …)`, `deserializeObject<ProjectFile>("project")`), as scenes do. A kind string the reader does not know is kept as an error, not a silent texture: `ProjectAsset` holds the read string until `checkProjectFile` turns it into a kind. The builder decides how.
- `checkProjectFile` names each problem by its field path: `assets[1].kind: must be "texture", "atlas" or "font"`. It goes on past a bad entry, so all the problems are listed, and returns false if there is any.

- [ ] **Step 1: Write the failing tests** in `/test/projectfile.cc`:
  - `project_file_test.write_then_read_is_the_same`: build the spec section 1 example in C++, save it, and read it back. Expect an equal `ProjectFile`: `width == 800`, `clear == {16,16,24}`, the atlas asset's `atlas == "assets/tiles.json"`, the font's size 32, and `Paddle`'s `speed` a double 400.0, not an int.
  - `project_file_test.missing_fields_take_defaults`: a saved project holding only `name` reads as 1280×720, with an empty scene and no assets, components or scripts.
  - `project_file_test.each_problem_is_named_by_its_path`: a project with an asset with no `path`, an asset of kind `"sound"` (written by hand into the file), two assets named `"ball"`, a font of size 0 and a width of 0. Expect exactly these five errors: `assets[0].path: missing`, `assets[1].kind: must be "texture", "atlas" or "font"`, `assets[3].name: "ball" is used twice`, `assets[4].size: must be positive`, `width: must be positive`. The return value is false.
  - `project_file_test.a_file_without_a_project_is_one_error`: a scene `.sz` and an empty file each give one error starting `project.sz: no project in this file`.
  - `project_file_test.a_missing_file_is_one_error`.
- [ ] **Step 2: Run them.** `cd /release && make -j4 t1 && ./t1 --gtest_filter='project_file_test.*'`. Expected: build failure (no `projectfile.h`).
- [ ] **Step 3: Implement** the specializations and the three functions.
- [ ] **Step 4: Run** the filter, then the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "Engine: project.sz, the project file the editor writes and the runner reads".

---

### Task 2: An unowned component name is an error, not a crash

**Files:** `/src/Engine/Compiler/componentattach.cpp:33` (the StandardComponent branch); test `/test/scriptattach.cc`.

**Interfaces:**
- Produces: `attachComp(name, ...)`, when `name` has no attach handler and `registry.hasStandardComponent(name)` is false, throws `no system owns the component '<name>': own it with createSystem(...).ownComponent("<name>")`. This is the same wording `registerScriptCollision` uses (`/src/Engine/ECS/entitysystem_full.cpp:47`). It covers both `entity.attachComp` and the module-level `ecs.attachComp`.

- [ ] **Step 1: Write the failing test** `script_attach_test.an_unowned_component_is_an_error`: a script runs `var e = createEntity()` then `e.attachComp("Nobody", "x", 1)`. Expect `RUNTIME_ERROR`, a log line containing `no system owns the component 'Nobody'`, and no crash. Add a second case, `script_attach_test.an_owned_component_still_attaches`: with a script system owning `Somebody`, the attach works and `x == 1`.
- [ ] **Step 2: Run** `./t1 --gtest_filter='script_attach_test.*'`. Expected: the first test crashes or fails.
- [ ] **Step 3: Implement** the check before `_attach`.
- [ ] **Step 4: Run** the filter, the full `./t1` and `./test_chronicle`. Expected: PASS. If a game attaches an unowned name, it crashed before this change, so it surfaces as a test failure here. Fix that caller rather than loosen the check.
- [ ] **Step 5: Commit** "PgScript: attaching a component no system owns is an error, not a crash".

---

### Task 3: Collision chooses its checked layers from script, and is saved

**Files:** `/src/Engine/2D/collisionsystem.cpp:827-859` (`attachCollisionComponent`), `/src/Engine/2D/collisionsystem.h:102-149` (`CollisionComponent`), plus a `serialize`/`deserialize` specialization for it beside the component; test `/test/collision2d.cc`.

**Interfaces:**
- Produces:
  - `attachComp("Collision", "layerId", 1, "scale", 1.0, "checkLayers", [0, 2])`. With `checkLayers`, the component checks exactly those layers (`checkSpecificLayerFlag = true`, `checkLayerId = {0, 2}`). Without it, the behaviour is today's (layer 0).
  - `CollisionComponent` serializes `layerId`, `scale`, `checkSpecificLayerFlag` and `checkLayerId`, and is registered for `deserializeComponent` under its type name, so a scene or a prefab brings it back.

- [ ] **Step 1: Write the failing tests:**
  - `collision_test.check_layers_from_script`: after the attach above, the component has `layerId == 1` and `checkLayerId == {0, 2}`. A body on layer 2 overlapping it gives a `CollisionEvent`, and a body on layer 3 gives none.
  - `collision_test.a_collision_comes_back_from_its_serialized_entity`: serialize an entity holding Position and that Collision with `serialize(archive, Entity)`. Deserialize it into a new entity through `ecs.deserializeComponent`. The fields are equal.
- [ ] **Step 2: Run** `./t1 --gtest_filter='collision_test.*'`. Expected: both FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full `./t1`. Expected: PASS.
- [ ] **Step 5: Commit** "Collision: checked layers from script; a Collision is saved with its entity".

---

### Task 4: Scenes: script components round-trip, `NameScene`, and the `scene` module

**Files:** `/src/Engine/Scene/scenemanager.cpp:505` (`NameScene` condition); create `/src/Engine/Scene/scenemodule.h`; `/src/Engine/Init/scriptmodules.cpp` (register it); tests `/test/scenesystem.cc`.

**Interfaces:**
- Produces:
  - The `scene` module, in every script VM: `load(name)` sends the typed `LoadScene{"scenes/" + name + ".sz"}`. It throws `scene.load: no scene system` when `SceneElementSystem` is missing, and `scene.load: no file scenes/<name>.sz` when the file does not exist (checked at call time, relative to the current directory, which is the program's folder under `columba`).
  - `NameScene` renames when the loaded scene is a file scene or nothing has loaded yet (`currentLoadedScene != SceneToLoadFlag::SystemScene`).

- [ ] **Step 1: Write the failing tests** in `/test/scenesystem.cc`. Each uses a temp folder and runs `executeOnce` until `NewSceneLoaded` is seen:
  - `scenesystem_test.a_script_component_round_trips_through_a_scene`: a script system owns `Velocity` with defaults `vx 0`, `vy 0`. An entity with `SceneElement`, Position `x 10` and `Velocity` `vx 3` is saved with `SaveScene`. All `SceneElement` entities are removed, and the scene is loaded with `LoadScene`. Expect one `SceneElement` entity with `x == 10` and a `Velocity` whose `vx == 3`.
  - `scenesystem_test.loading_the_scene_again_replaces_it`: load the same scene twice. Expect one entity, not two (this is the block breaker rebuild).
  - `scenesystem_test.a_file_scene_can_be_renamed`: after a load, `NameScene{"b.sz"}`, then `SaveScene{}`, writes `b.sz`, and no error is logged.
  - `scenesystem_test.scene_load_from_script`: `scenes/main.sz` is written as above. A script calls `import "scene"` then `load("main")`, and the entity appears. `load("nope")` is `RUNTIME_ERROR` with `no file scenes/nope.sz`.
- [ ] **Step 2: Run** `./t1 --gtest_filter='scenesystem_test.*'`. Expected: the round trip may already pass (runner phase 2, task 4). The rename and `load` tests FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, the full `./t1` and `./test_chronicle`. Expected: PASS.
- [ ] **Step 5: Commit** "Scene: the scene module, renaming a file scene, a script component in a scene".

---

### Task 5: `columba <folder>` applies `project.sz`

**Files:** create `/src/Engine/Project/projectapply.h/.cpp` (in `ENGINESOURCE`); modify `/examples/Columba/runneroptions.*`, `main.cpp`, `application.*`; tests `/test/runneroptions.cc`, `/test/projectfile.cc`.

**Interfaces:**
- Consumes: Task 1 (`ProjectFile`, `readProjectFile`), Task 4 (`LoadScene` path form).
- Produces:
  ```cpp
  namespace pg {
      // Before the program runs: window (title, clear colour), assets, data components. The size goes through EngineConfig before the window opens.
      bool applyProjectSetup(EntitySystem& ecs, MasterRenderer& renderer, WindowRequests& window, const ProjectFile& project, std::vector<std::string>& errors);
      // After main.pg and scripts: the first scene
      void applyProjectStart(EntitySystem& ecs, const ProjectFile& project);
  }
  ```
  - Assets: `texture` → `queueRegisterTexture(name, path)`, `atlas` → `queueRegisterAtlasTexture`, and `font` → `TTFTextSystem::registerFont(path, name, size)`. A missing file is an error naming the asset.
  - Data components: one script system named `"Project components"`, made in C++ as `build` makes a `StandardSystemImpl` (`/src/Engine/ECS/ecsnativemodule.h:453`), owning each component with its fields as defaults, `saveLoadEnabled = false`, and no hooks.
  - `applyProjectStart` sends `LoadScene{"scenes/<scene>.sz"}` when `scene` is set.
- Runner, after `columba` has changed into the program folder:
  - `columba <path>`: a folder means `<folder>/main.pg`.
  - `--width`/`--height` given on the command line win over `project.sz`'s size. `title`, or the name when the title is empty, and `clear` go through `WindowRequests`.
  - If `project.sz` sits in the program folder, `main.pg` may be missing. The order is: read the project (on errors, print each as `columba: project.sz: <error>` and exit 1, before the window opens); size into `EngineConfig`; `applyProjectSetup`; `main.pg` if present; each of `scripts` on the program VM, in order (a failing script stops the run, like a failing `main.pg`); `applyProjectStart`.
  - With no `project.sz`, nothing changes.

- [ ] **Step 1: Write the failing tests:**
  - `runner_options_test.a_folder_is_its_main_pg` and `runner_options_test.a_folder_with_a_project_needs_no_main_pg`: a temp folder with only `project.sz` is accepted; a folder with neither file is refused with `columba: <folder> has no main.pg or project.sz`. The second is decided in `main.cpp`'s check; move that check into a testable `resolveProgram(const std::string& given, std::string& mainPg, std::string& projectFile, std::string& error)` in `runneroptions.cpp`.
  - `project_apply_test.components_are_owned_with_their_defaults`: after `applyProjectSetup` with `Brick {hp: 1}`, a script `e.attachComp("Brick")` works and `e["Brick"].hp == 1`. A second test, `project_apply_test.a_missing_asset_file_is_an_error`, expects `assets[0] "ball": no file assets/ball.png`.
- [ ] **Step 2: Run** `./t1 --gtest_filter='runner_options_test.*:project_apply_test.*'`. Expected: build failure.
- [ ] **Step 3: Implement.** `WindowRequests` is the object behind the `window` module (`/src/Engine/Systems/windowrequests.h`).
- [ ] **Step 4: Run** the filter and the full `./t1`. Then `make -j4 Columba` and check that `./columba/columba ../examples/Columba/samples/hooks/main.pg --quit-after 2` still exits 0.
- [ ] **Step 5: Commit** "Columba: a project folder, its project.sz applied at start".

---

### Task 6: The editor core library and its one undo history

**Files:** create `/src/Editor/Core/history.h/.cpp` and `/src/Editor/Core/commands.h/.cpp`; in `/CMakeLists.txt`, a static library `ColumbaEditorCore` (sources `/src/Editor/Core/*.cpp`, linking `ColumbaEngine`, under `BUILD_EDITOR`), linked by `ColumbaEngineEditor`, and a gtest binary `test_editor` (`/test/editor/*.cc`); test `/test/editor/history.cc`.

**Interfaces:**
- Produces, in `namespace pg::editor`:
  ```cpp
  struct Command {
      virtual ~Command() = default;
      virtual void execute(EntitySystem& ecs) = 0;
      virtual void undo(EntitySystem& ecs) = 0;
      virtual void remapId(_unique_id from, _unique_id to) {}       // an entity this command names was re-created under a new id
      virtual std::string label() const = 0;                         // "Move", "Delete", "Import ball.png"... for the Edit menu
  };
  class History {
  public:
      explicit History(EntitySystem& ecs);
      void execute(std::unique_ptr<Command> command);                // runs it, pushes it, clears redo
      void push(std::unique_ptr<Command> command);                   // already done (a drag that ended): pushes it without running
      bool undo(); bool redo();
      void beginGroup(const std::string& label); void endGroup();    // nests; the outermost group is one undo step
      void remapId(_unique_id from, _unique_id to);                  // over every stored command
      uint64_t revision() const;                                     // changes on execute, push, undo, redo; the session compares it to its saved one
  };
  // The commands of phase 1
  std::unique_ptr<Command> setField(_unique_id id, std::string component, std::string field, std::string before, std::string after);
  std::unique_ptr<Command> createEntity(std::string serializedEntity);   // one entity as serialize(Entity) writes it; it gets SceneElement
  std::unique_ptr<Command> deleteEntity(_unique_id id);                  // keeps the serialized entity for undo
  std::unique_ptr<Command> duplicateEntity(_unique_id id, float dx, float dy);
  std::unique_ptr<Command> attachComponent(_unique_id id, std::string component);
  std::unique_ptr<Command> detachComponent(_unique_id id, std::string component);  // keeps the component's fields for undo
  std::unique_ptr<Command> writeFile(std::string path, std::optional<std::string> after);  // nullopt: delete; keeps what was there (or that nothing was)
  std::unique_ptr<Command> copyFile(std::string from, std::string to);  // undo removes `to`
  ```
  - Field values pass as strings through the component proxies (`ComponentProxyRegistry` getters and setters, as the inspector does today at `/src/Editor/Gui/inspector.cpp:259-317`).
  - Creating an entity, and undoing a delete, gives a new id. The command that did it calls `History::remapId(old, new)`, so the commands before and after it follow the entity. A command therefore gets its `History` when it is pushed (`Command` keeps a `History*` set by `push`/`execute`; my call, rather than a global).
  - Move, resize and rotate are `setField` groups on `PositionComponent` (`x`, `y`, `width`, `height`, `rotation`), pushed when the drag ends.

- [ ] **Step 1: Write the failing tests** in `/test/editor/history.cc`, on an `EntitySystem` with the scene system and a test fixture that makes a `SceneElement` sprite:
  - `history_test.set_field_undo_redo`: x 10 → 50, undo gives 10, redo gives 50.
  - `history_test.a_group_is_one_step`: a group of 3 moves undoes in one `undo()`.
  - `history_test.undo_past_a_delete_follows_the_new_id`: move (10 → 50), delete, undo (the entity is back with a new id, x 50), undo (x 10 on the new id), redo twice (x 50, then gone).
  - `history_test.duplicate_is_a_copy_offset`: duplicate with (16, 16) gives a second `SceneElement` entity with all the components, shifted by 16; undo removes it.
  - `history_test.detach_then_undo_keeps_the_fields`: Simple2DObject colours survive detach plus undo.
  - `history_test.write_file_undo_restores_the_old_contents_or_absence`: a new file, then an overwritten one.
  - `history_test.revision_moves_on_every_change`.
- [ ] **Step 2: Run** `cd /release && cmake . && make -j4 test_editor && ./test_editor`. Expected: build failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_editor`. Expected: PASS. Also `make -j4 ColumbaEngineEditor` still builds, since the old history has not been removed yet.
- [ ] **Step 5: Commit** "Editor: a core library, one undo history, every edit a command".

---

### Task 7: The editor app on the new history

**Files:** `/src/application.cpp` (`EntityFinder`, `DragSystem`, setup), `/src/Editor/Gui/inspector.h/.cpp` (remove `InspectorCommandHistory`, `InspectorCommands` and its subclasses, and `idStack`; property edits go through `setField`), `/src/Editor/Gui/contextmenu.cpp`, `/src/Editor/Gui/entitylist.cpp:101`; delete `/src/Editor/Gui/optiontab.*` and `/src/Editor/Gui/componenttab.*`.

**Interfaces:**
- Consumes: Task 6.
- Produces:
  - `EditorCore` is a system that owns the `History` and, later, the project and the scene session (Tasks 8–10). Editor systems reach it through `ecsRef->getSystem<EditorCore>()` and call `history.execute` or `history.push` directly. A command does not travel in an event, because events are copied and a command is a `unique_ptr`. `EditorCore` handles the undo and redo keys itself.
  - The top bar's Open/Save dialogs (`*.sc`, `/src/Editor/Gui/contextmenu.cpp:260-301`) are removed. Task 8 replaces them with the project's own scene saving, in `.sz`.
  - Keys: Ctrl+Z undoes, Ctrl+Y and Ctrl+Shift+Z redo, Ctrl+D duplicates the selection (offset one grid step, or 16 px with the grid off), Delete deletes it. Each one goes through the history.
  - "+ Component" is built for the selected entity when the selection changes (today's menu is built once, with id 0). It lists the engine components with proxy metadata, and an attach is an `attachComponent` command.
  - The right-click menu offers Sprite (a `Texture2D` named `"None"`), Shape (`Simple2DObject` square) and Text (`TTFText`, font `"default"` when the project has none). Each is a `SceneElement` with Position and Viewport, created through `createEntity`. Button, TextInput, List, RoundRect and Sentence are removed.
  - The entity list shows `SceneElement` entities only.

- [ ] **Step 1: Write the failing test** `/test/editor/editorcore.cc`, `editor_core_test.a_drag_is_one_undo_step`: drive a drag through `DragSystem` (mouse click on the entity, two mouse moves, release). One `history.undo()` brings back the start position. Move `EntityFinder` and `DragSystem` out of `application.cpp` into `/src/Editor/Gui/sceneview.h/.cpp` so the test can create them.
- [ ] **Step 2: Run** `./test_editor --gtest_filter='editor_core_test.*'`. Expected: FAIL.
- [ ] **Step 3: Implement** all the interfaces above.
- [ ] **Step 4: Run** `./test_editor` and `make -j4 ColumbaEngineEditor`. Then a manual check, from `/release`: `./ColumbaEngineEditor`. Add a Shape from the right-click menu, drag it, resize it, Ctrl+Z twice (it goes back, then disappears), Ctrl+Y twice, Ctrl+D, Delete, and change `x` in the inspector, then undo it.
- [ ] **Step 5: Commit** "Editor: every edit in the window goes through the one history".

---

### Task 8: Projects: create, open, recent; the scene session

**Files:** create `/src/Editor/Core/editorproject.h/.cpp`, `/src/Editor/Core/scenesession.h/.cpp`, `/src/Editor/Gui/startscreen.h/.cpp`; replace the stub in `/src/Editor/Gui/projectmanager.*` with them; tests `/test/editor/project.cc`, `/test/editor/scenesession.cc`.

**Interfaces:**
- Consumes: Task 1 and Task 6.
- Produces:
  ```cpp
  namespace pg::editor {
      struct EditorProject { std::string folder; ProjectFile file; std::string path(const std::string& relative) const; };
      bool createProject(const std::string& folder, const std::string& name, EditorProject& out, std::string& error);  // the Empty template
      bool openProject(const std::string& folder, EditorProject& out, std::vector<std::string>& errors);
      struct Preferences { std::vector<std::string> recent; float gridStep = 16; bool gridSnap = true; };   // recent: newest first, at most 10, existing folders only
      Preferences loadPreferences(const std::string& path);  void savePreferences(const std::string& path, const Preferences&);
      std::string preferencesPath();   // $XDG_CONFIG_HOME or ~/.config, + /columba/editor.sz
      struct SceneSession {
          std::string name;                         // "main": scenes/main.sz
          uint64_t savedRevision = 0;
          bool dirty(const History& h) const;       // h.revision() != savedRevision
      };
  }
  ```
  - The Empty template is `project.sz` (`name`; window 1280×720; `scene: "main"`), an empty `scenes/main.sz` written by `SaveScene` on an empty ECS, and empty `assets/` and `systems/` folders. There is no `main.pg`. `createProject` refuses a folder that is not empty.
  - Opening a project loads its assets into the editor (Task 10 adds the panel), declares its data components the way the runner does (`applyProjectSetup` with the editor's renderer, keeping its window settings out of the editor's window), and loads `scenes/<scene>.sz`.
  - Saving (Ctrl+S, File → Save) writes the scene to `<folder>/scenes/<name>.sz`, with each entity's world position and **viewport 0**, whatever the editor camera shows. The mechanism is the builder's choice; the test pins it.
  - The title bar reads `<project name> — <scene>` with a `•` when the scene is dirty. Closing the window, or opening another project, while dirty asks Save / Discard / Cancel (tinyfiledialogs).
  - Start screen: the recent projects (a click opens one), Open folder… (a tinyfiledialogs folder dialog), and New project… (a folder dialog, then a name). The editor shows it at launch and on File → Close project. A project that fails to open shows its errors on the start screen.

- [ ] **Step 1: Write the failing tests:**
  - `editor_project_test.create_then_open`: the folder holds `project.sz`, `scenes/main.sz`, `assets/` and `systems/`; `openProject` succeeds with `scene == "main"`.
  - `editor_project_test.create_refuses_a_non_empty_folder`.
  - `editor_project_test.open_without_project_sz_is_refused` (the error names the folder).
  - `editor_project_test.recent_keeps_ten_newest_first_and_drops_missing_folders`.
  - `scene_session_test.a_saved_scene_has_world_positions_and_viewport_0`: in the editor setup, with the camera panned by (200, 100) and zoomed ×2, an entity at world x 40 saves as x 40, viewport 0. Re-opening shows it at x 40 under the editor camera.
  - `scene_session_test.dirty_follows_the_history`: a move makes it dirty, save makes it clean, undo after a save makes it dirty again.
- [ ] **Step 2: Run** `./test_editor --gtest_filter='editor_project_test.*:scene_session_test.*'`. Expected: build failure.
- [ ] **Step 3: Implement.** The scene-view part of the viewport test needs Task 9's camera. Write that test now; it may stay red until Task 9 is done, so say so in the commit if it does.
- [ ] **Step 4: Run** `./test_editor`, build the editor, and check manually: New project in `/tmp/claude-…` (any empty folder), add a shape, Ctrl+S, close. Open the project from the recent list; the shape is there.
- [ ] **Step 5: Commit** "Editor: projects (new, open, recent) and the scene saved into them".

---

### Task 9: The scene view: editor camera, game frame, grid

**Files:** `/src/Editor/Gui/sceneview.h/.cpp`, create `/src/Editor/Core/snapping.h`; test `/test/editor/snapping.cc`.

**Interfaces:**
- Consumes: `CameraSystem` (`/src/Engine/2D/camerasystem.h`).
- Produces:
  ```cpp
  namespace pg::editor {
      float snap(float value, float step);                         // nearest multiple; step <= 0 leaves the value
      struct EditorCameraView { float x, y, zoom; };                // world top-left, zoom
      constant::Vector2D screenToWorld(const EditorCameraView&, float sx, float sy);
      constant::Vector2D worldToScreen(const EditorCameraView&, float wx, float wy);
  }
  ```
  - The editor creates a `CameraSystem` for the scene. Scene entities draw through its viewport, and the editor's panels stay on the screen viewport. Zoom is from the wheel (0.25 to 8). Pan is a middle-drag, or a right-drag that moves more than 4 px, so that a still right-click keeps the context menu. Home re-centres on the game frame at zoom 1.
  - `EntityFinder`, `DragSystem` and the handles convert the mouse with `screenToWorld`. A drag moves by world distance. Move and resize snap the dragged edge or corner to `gridStep` when `gridSnap` is on; hold Alt to drag without snapping.
  - The game frame: an outline of `width × height` from `project.sz` at world (0, 0), always drawn, never selectable, never saved.
  - The grid: lines every `gridStep` world pixels, drawn only when they would be 6 screen pixels apart or more. View → Grid toggles snapping; View → Grid step… sets the step. Both are saved in the preferences.

- [ ] **Step 1: Write the failing tests:** `snapping_test.snap_rounds_to_the_nearest_step` (17 → 16, 24 → 32 with step 16; 7.3 → 7.3 with step 0), and `snapping_test.screen_world_round_trip` for zoom 1, 2 and 0.5 and a panned camera. Make `scene_session_test.a_saved_scene_has_world_positions_and_viewport_0` from Task 8 pass.
- [ ] **Step 2: Run** `./test_editor --gtest_filter='snapping_test.*:scene_session_test.*'`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_editor`, build, and check manually: zoom in, pan, place a shape, and drag it so it snaps to the grid. Alt-drag does not snap. Selecting at zoom 2 picks what is under the mouse. The game frame shows the project's size.
- [ ] **Step 5: Commit** "Editor: the scene view, with a camera, the game frame and a grid".

---

### Task 10: The Assets panel

**Files:** create `/src/Editor/Core/assetimport.h/.cpp`, `/src/Editor/Gui/assetpanel.h/.cpp`; test `/test/editor/assetimport.cc`.

**Interfaces:**
- Consumes: Task 6 (`copyFile`, `writeFile`, groups), Task 8 (`EditorProject`).
- Produces:
  ```cpp
  namespace pg::editor {
      std::optional<AssetKind> kindOf(const std::string& file);   // .png -> Texture, or Atlas when a .json of the same stem sits beside it; .ttf/.otf -> Font
      // The group of commands that imports `file`: copy into assets/ (and its atlas .json), add the entry, write project.sz
      std::unique_ptr<Command> importAsset(const EditorProject& project, const std::string& file, std::string& name, std::string& error);
  }
  ```
  - The name is the file's stem, made unique with `_2`, `_3` and so on, and checked against the project's names. A file already inside `assets/` is not copied. When the target file exists, the copy gets the same suffix as the name.
  - After the import, the asset is loaded into the editor at once (texture, atlas or font). Undo removes the file and the entry, and unloading from the editor is not needed.
  - The panel is a bottom tab "Assets": one tile per asset (a preview for textures and atlases, the name for fonts) and an Import… button (a tinyfiledialogs multi-select of `*.png *.ttf *.otf`). Dropping files from the desktop (`SDL_DROPFILE`) imports them as well. It is refilled in place when `project.sz` changes.
  - Dragging a texture tile onto the scene view creates a sprite there: `SceneElement`, Position at the drop's world point, snapped, with the image's own size from `readImageSize`, Viewport, and `Texture2D` with the asset's name. It is one `createEntity`.

- [ ] **Step 1: Write the failing tests:**
  - `asset_import_test.kind_from_the_file`: png → Texture, png beside a same-stem json → Atlas, ttf → Font, txt → nullopt.
  - `asset_import_test.import_copies_and_adds_the_entry`: after execute, `assets/ball.png` exists and `project.sz` holds `{"name":"ball","path":"assets/ball.png","kind":"texture"}`.
  - `asset_import_test.undo_removes_the_file_and_the_entry`, and redo brings both back.
  - `asset_import_test.a_second_file_of_that_name_gets_a_new_name`: a different `ball.png` gives `ball_2` and `assets/ball_2.png`; the first file is unchanged.
  - `asset_import_test.a_file_already_in_assets_is_not_copied`.
- [ ] **Step 2: Run** `./test_editor --gtest_filter='asset_import_test.*'`. Expected: build failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_editor`, build, and check manually: import a png and a ttf, drag the png onto the view (a sprite at its size), Ctrl+Z (the sprite goes), Ctrl+Z again (the import goes, including the file in `assets/`).
- [ ] **Step 5: Commit** "Editor: the Assets panel, import and drag onto the scene".

---

### Task 11: Exit test: a scene made in the editor runs under `columba`

**Files:** create `/examples/Columba/samples/project/` (made with the editor, then committed: `project.sz`, `scenes/main.sz`, `assets/`), `/examples/Columba/README.md` (a "Projects" section), `/docs/EDITOR.md` (start: projects, the scene view, keys, assets).

- [ ] **Step 1: Make the project in the editor:**
  - New project `samples/project`, named "Project sample", window 800×600.
  - Import `/examples/Columba/samples/hooks/pointer.png` and a font.
  - Place three sprites, a red shape and a text, snapped to the grid, with one sprite half outside the game frame.
  - Save.
- [ ] **Step 2: Run it:** `cd /release && ./columba/columba ../examples/Columba/samples/project --quit-after 3`. Expected: exit 0, no error lines, and the window shows the scene as the editor's game frame did, with the half-outside sprite cut at the edge. Compare screenshots: take one of the window (window class `columba`, `xwd -id` and `xwd2png.py`) and one of the editor's game frame at zoom 1.
- [ ] **Step 3: Add a regression** `project_apply_test.the_project_sample_loads`: it reads `/examples/Columba/samples/project/project.sz`, applies it on a headless ECS and loads the scene. Expect five `SceneElement` entities and no error. Run `./t1`, `./test_editor` and `./test_chronicle`. Expected: PASS.
- [ ] **Step 4: Write the docs.** The README gets a "Projects" section: the folder layout, the keys of `project.sz`, and the start order. `/docs/EDITOR.md` gets the phase 1 parts.
- [ ] **Step 5: Commit** "Editor: phase 1 exit, a project made in the editor runs under columba".
