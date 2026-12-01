# ColumbaEngineEditor: a simple game or simulation without C++

Date: 2026-11-20. Status: design, awaiting approval.

## Why

The runner (`/docs/superpowers/specs/2026-11-20-pgscript-runner-design.md`) removes C++ from the
logic of a program: `columba main.pg` opens a window and the scripts do the rest. What it leaves in
code is everything visual: where things are, what they look like, which assets exist. Placing 60
bricks or tuning a boid's sprite in code is slow and nobody's idea of fun.

The editor is the other half. The author wants to make a simple game or simulation **only through
the editor plus PgScript**: scenes, assets and wiring in the editor, logic in `.pg` files, never a
C++ file. The editor core is C++ (the author's decision), and everything that is personalisation
or extension is PgScript, so people can customise the editor and write extensions in the same
language they write their games in.

## Who it is for

1. The author, making the two acceptance projects below and later small games and tools.
2. Anyone using the runner who wants a scene view instead of coordinates in code, and anyone who
   wants to bend the editor to their game with a script (a tool, a panel, a drawer for their
   component).

## Success

Two projects made from **New Project → Empty** to **Play**, without opening a C++ file and without
a line of script whose only job is to place entities:

1. **Block breaker**, the game `/examples/BlockBreaker` is today (45-line `main.pg`, 11 hook
   scripts, a C++ host that registers collisions):
   - paddle, ball and walls placed in the scene view; bricks placed with a **grid fill** tool
     (prefab, rows, columns, spacing);
   - **Collision** added in the inspector; the collision handlers ("ball hits brick") are the only
     code, in `.pg` files;
   - Play gives the game; Stop gives back the scene as edited.
   - Same game as today (my call on the bar): rows of different bricks with their own texture and
     points, lives, score, the wall rebuilt when cleared. Rows are one prefab each, placed with one
     grid fill each, so no per-instance overrides are needed; the rebuild is `scene.load("main")`,
     which replaces the loaded scene (section 1). Lives and score live in a system's components or
     `sysData`.
2. **Boids**:
   - one boid made and saved as a **prefab**, spawned by the hundred from a script;
   - script components (`Velocity` with `vx`, `vy`) visible and editable in the inspector, with
     their defaults;
   - Play shows the frame time (this sample is also an optimizer target, as in the runner spec).

Both finished projects ship as **New Project templates** next to the runner's samples.

And: an extension written in PgScript can add a menu item, a panel, a scene-view tool, an
inspector drawer for a component, a keybinding and a project template, and reloads when its file
is saved. The grid fill tool is itself such an extension.

## Goals, non-goals, anti-goals

Goals
- A project format the editor writes and `columba` runs, unchanged.
- Scene editing: place, move, resize, rotate, duplicate, delete, grid snap, pan and zoom, undo.
- Assets: import, name, preview, use.
- Components: engine and script components in the inspector; data-only components made in the
  editor.
- Prefabs: save an entity as a prefab, place it, spawn it from script, change it once for all.
- Systems: see the project's systems, make a new one or a collision handler from a template, open
  it in an external text editor.
- Play/Stop.
- PgScript extensions through an `editor` module (approach A below).

Non-goals (v1)
- Tilemap painting (the runner's tiles sample covers it), animation timeline, particle editor,
  visual scripting, 3D, audio tools.
- A code editor inside the editor. Scripts open in the user's editor; the runner's hot reload
  picks up saves.
- Multi-selection and box selection.
- Inspecting or editing the live state of a running game.
- Web export (runner phase 4) and packaging the editor.
- Custom asset importers from extensions.
- Dockable, rearrangeable panels. The layout is fixed in v1; extension panels go in named slots.

Anti-goals: it fails even if it works when
- the project format is the editor's own and `columba` needs a converter, or a project made in the
  editor runs differently under `columba` than in Play;
- a project needs the editor to run;
- an extension can only do what a fixed list of callbacks allows, or keeps its state where the ECS
  cannot see it (a second model next to the ECS: the runner's anti-goal, applied to the editor);
- an edit made in the editor (to the scene, a prefab, the assets or `project.json`) cannot be
  undone while the editor is open;
- a crash in a game's script takes the editor and the unsaved scene with it;
- existing games, tests or VM benchmarks change.

## Constraints

- Builds on the runner. **The editor starts once the runner is in place** (author's choice). As
  of 2026-11-30: phases 1, 2 and 3a (program API) are built; 3b (hot reload that keeps the state)
  is parked (`/examples/Columba/TODO.md`) and the editor does not need it, because an extension
  is *restarted* on save, not reloaded in place (section 9): the editor removes the extension's
  systems and entities and runs its `main.pg` again, and watches the extension folders itself.
  3c (samples) is not needed; runner phase 4 (web) is not needed. Editor phase 1 then builds the runner additions listed in
  "Open with the runner" itself, so no two sessions edit the runner at once. Where the editor needs
  something from the runner, it is an engine or runner feature, not editor-only code (sections 1, 6).
- Native builds only (`BUILD_EDITOR`), as today.
- Work on the `Chronicle` branch in this tree; parallel sessions share it (no stash, no whole-file
  rewrites of shared files).
- Tools and code generation in PgScript, never Python.
- The author runs builds and tests (`make <target>` without `-j`) unless they say otherwise.
- UI is updated in place: panels are resized and refilled; a rebuild only for a change of layout
  (the inspector selecting another entity refills, it does not rebuild).

## Approaches

The editor core is C++ (author's decision). The choice was how extensions work.

- **A. Extensions are ordinary PgScript programs plus an `editor` module.** An extension is a
  folder with a `main.pg`, written like a runner program: `createSystem` with function handlers,
  state in components and `sysData`. It listens to editor events, reads editor state as
  components, and registers UI and tools through `editor`. One skill for game and editor; hot
  reload for free; no second model. Costs: depends on runner phases 2 and 3; the C++ editor must
  expose its state as components and events.
- **B. A fixed plugin API** (callbacks such as `onSelect`, `drawInspector`, one VM per extension,
  like Godot's `EditorPlugin`). Simpler and sooner, but extensions cannot add systems or keep state
  the ECS sees: a second model, which the runner spec rules out.
- **C. Most of the editor in PgScript**, C++ only for viewport, gizmos and inspector core. Most
  customisable and proves the API, but far from v1, blocked on the runner, and an inspector in
  script may be slow over many entities.

**Picked: A** (author), with one idea from C: a built-in feature, the grid fill tool, is written as
an extension so the API is proven by our own use.

## How it works

### 1. The project: one format for editor and runner

A project is a folder:

```
mygame/
  project.json     name, window, first scene, assets, data components, scripts
  main.pg          optional; the runner's entry point, run first
  scenes/          main.sz, level2.sz ...
  prefabs/         brick.sz, boid.sz ...
  assets/          ship.png, font.ttf, tiles.png + tiles.json ...
  systems/         ball.pg, ball_brick.pg ...  (systems and collision handlers)
  extensions/      project-local editor extensions (optional)
```

`project.json` (my call on name and shape; JSON because the engine reads and writes it in C++
with `/src/Engine/Helpers/json.hpp` and scripts read it with the `json` module, while YAML is read
only through a PgScript parser the runner does not ship):

```
{
  "name": "Block breaker",
  "window": {"width": 800, "height": 600, "title": "Block breaker", "clear": [16, 16, 24]},
  "scene": "main",
  "assets": [
    {"name": "ball", "path": "assets/ball.png", "kind": "texture"},
    {"name": "tiles", "path": "assets/tiles.png", "atlas": "assets/tiles.json", "kind": "atlas"},
    {"name": "title", "path": "assets/font.ttf", "kind": "font", "size": 32}
  ],
  "components": [
    {"name": "Brick", "fields": {"hp": 1}},
    {"name": "Paddle", "fields": {"speed": 400.0}}
  ],
  "scripts": ["systems/ball.pg", "systems/ball_brick.pg"]
}
```

`scene` names a file in `scenes/` without its `.sz`; every path is relative to the project
folder.

**The runner reads it.** When `project.json` sits next to `main.pg` (or `columba` is given the
folder), the runner, before anything else: applies `window`, loads `assets`, declares
`components` with their defaults, runs `main.pg` if present, runs each file in `scripts` in order,
then loads `scene`. A project with no `project.json` behaves exactly as the runner spec says. This
is a runner addition: it belongs in the runner spec, and the runner session must agree to it
before editor phase 1 (see "Open with the runner").

**Saved state and the start scene** (my call). The runner saves script systems' state by default.
When a saved state exists, the runner restores it and does not load `scene`; with none, it loads
`scene`. `columba --fresh` ignores the saved state and writes none; Play always uses it, so Play
starts from the edited scene every time.

The editor never edits `.pg` files except to create them from a template; everything it manages is
in `project.json`, `scenes/` and `prefabs/`. That is why `scripts:` exists rather than the editor
appending lines to `main.pg`.

**From script**, two engine modules (engine features, any host gets them):
- `scene.load(name)`: loads `scenes/<name>.sz` (sends the typed `LoadScene` that
  `SceneElementSystem` listens to; `ecs.sendEvent` sends a `StandardEvent`, which it ignores).
  It replaces what is loaded: `SceneElementSystem` already removes every `SceneElement` entity
  before loading, so calling it on the current scene rebuilds it.
- `prefab.spawn(name, overrides)`: makes an entity from `prefabs/<name>.sz`, with field overrides
  such as `{Position: {x: 10, y: 20}, Velocity: {vx: 1}}`; returns the entity.

### 2. Scenes: the existing save and load, fixed

Scenes stay the `SceneElementSystem` format (`/src/Engine/Scene/scenemanager.cpp`): every
`SceneElement` entity, whole. Fixes it needs before a project can rely on it:
- **Id references remapped on load.** `idCorrelationMap` is filled and never used
  (`scenemanager.cpp:568-578`), so anchors between entities are lost.
- **Script components round-trip.** Runner phase 2 task 4 serializes a StandardComponent under its
  own name; the editor adds a test that a `Velocity` saved in a *scene* comes back as `Velocity`.
- **Collision serializes** (it has no serialize specialization today).
- **One extension, `.sz`.** The editor's dialogs use `.sc` (`/src/Editor/Gui/contextmenu.cpp:260-301`).
- `SceneFile::getType()` says `"SaveData"` while the root key is `"scenedata"`; `NameScene`'s
  condition at `scenemanager.cpp:505` is always true. Fix both.

Editor-only entities (selection outline, handles, panels) are never `SceneElement`, so they are
never saved. The entity list shows `SceneElement` entities only (today it shows every named
entity, `/src/Editor/Gui/entitylist.cpp:101`).

### 3. The editor window

Fixed layout in v1:

```
┌ File Edit View  [▶ Play]  [tools: select | move | grid fill ...] ┐
│ Entities  │                                  │ Inspector         │
│  paddle   │   scene view                     │  Position x y w h │
│  ball     │   (game frame outline,           │  Texture2D  ball ▾│
│  bricks ▸ │    grid, pan/zoom)               │  Collision layer… │
│           │                                  │  + Component      │
├───────────┴──────────────────────────────────┴───────────────────┤
│ Assets | Prefabs | Systems | Log      (extension panels: tabs)    │
└───────────────────────────────────────────────────────────────────┘
```

**Project start.** `ProjectSelectorScene` (a stub today) becomes the start screen: recent
projects, Open folder, New Project from a template (Empty, Block breaker, Boids, and any an
extension adds). Recent projects and editor preferences live in a user config folder (my call:
`~/.config/columba/editor.json`).

**Scene view.**
- An editor camera from `CameraSystem` (`/src/Engine/2D/camerasystem.h`): wheel zoom, middle-drag
  pan. `EntityFinder` and `DragSystem` work in screen coordinates today; they go through
  `screenToWorld`.
- The game frame (project window size) drawn as an outline, so you see what the game will show.
- Grid snap with a step set in View; snapping applies to move and resize.
- Select, move, resize, rotate: the existing systems (`/src/application.cpp:53-510`), single
  selection. Ctrl+D duplicates, Delete deletes.
- Drag an asset or a prefab from the bottom panel onto the view to place it.

**What is placed.** v1 scenes hold sprites (`Texture2D`), shapes (`Simple2DObject` and the other
2D objects) and text (`TTFText`), in world space under the editor camera, styled by their own
fields, not by the editor's theme (my call: the two games need no more than a score label). The
context menu's Button, TextInput and List entries are removed rather than fixed; UI widgets in
scenes come after v1. Anchor remapping on load (section 2) stays as a robustness fix.

**Undo and saving** (my call). Two kinds of edit:
- *Scene edits* (anything in the open scene) change the editor's copy and are written by Save
  (Ctrl+S) and by Play. The title bar marks unsaved changes; closing asks.
- *Project edits* write at once: import or rename an asset, new component, save as prefab, edit
  prefab, new system or collision handler. Each command keeps what it replaced (the previous
  contents of every file it wrote, the files it created), so its undo restores them, closed
  scenes included.

Both go in one history: the existing `InspectorCommandHistory`
(`/src/Editor/Gui/inspector.h:68-162`) becomes the editor's. Each command carries its own entity
(today a parallel `idStack` holds it). Every edit is a command: property change, create, delete,
duplicate, attach and detach component, place prefab, the project edits above, and a group command
for a multi-step edit (grid fill is one undo step). The history lasts while the editor is open.

**Existing code fixed on the way:** "Add Component" built once with id 0
(`/src/Editor/Gui/inspector.cpp:398-444`) becomes a menu built for the selection; the context
menu's "Texture"/"Shape 2D" create the wrong things (`contextmenu.cpp:101-255`); `optiontab` and `componenttab` are dead (not built, legacy
`UiComponent`) and are deleted.

### 4. Assets

The Assets panel lists `project.json`'s `assets` with a preview. Import (button or file drop)
copies the file into `assets/`, names it after the file (renamable), detects the kind (`.png` →
texture; `.png` with a same-name `.json` → atlas; `.ttf` → font) and loads it into the editor at
once. Texture and font fields in the inspector become a dropdown of asset names. Renaming an asset
updates the scenes and prefabs of the project that name it (my call: rename is rare and silent
breakage is worse).

### 5. Components and the inspector

**What the inspector shows.** Engine components with proxy metadata, as today, plus:
- **Script components** (`StandardComponent` under a runtime name): the inspector falls back to the
  component's own properties, one input per field, typed int, double, string or bool. Today they
  are skipped (`inspector.cpp:518`; metadata is registered only under `"StandardComponent"`).
- **Collision**: gets proxy metadata; fields `layer`, and the layers it checks as a list.
  (Script-attached colliders today only check layer 0, `/src/Engine/2D/collisionsystem.cpp:827-859`.)

**Where the component list comes from.** "+ Component" lists engine components with metadata,
`project.json`'s data components, and the components the project's systems declare with
`ownComponent(name, key, default, ...)`. The editor learns the last group from
`columba --describe <project>` (a runner addition, my call): it prints JSON of the systems, their
components with defaults, and the events they listen to. Runner 3b's `keepSystemDeclarations`
(209312d5, committed) already keeps only a program's system declarations as an AST transform;
`--describe` runs that, not the program, so no entity is made and no handler runs. The editor runs it when the project opens and when a project script is saved. The
game's code never runs inside the editor process.

**New component.** "+ Component → New…" asks for a name and fields with defaults and writes it to
`project.json`'s `components`. Block breaker's `Brick`, `Paddle`, `Ball` are made this way: they
are what collision handlers filter on.

### 6. Prefabs

A prefab is an entity saved alone to `prefabs/<name>.sz` (same entity format as a scene, built on
`serializeEntityToTable`/`deserializeEntityFromTable`, `/src/Engine/Compiler/ecsserialization.h`).
There is no entity prefab in the engine today.

- **Make**: right-click an entity → "Save as prefab". The entity becomes an instance of it.
- **Place**: drag from the Prefabs panel, or the grid fill tool.
- **Instance**: a placed instance has `PrefabInstance{name}`. Its components come from the prefab;
  only its `Position` is its own (my call for v1: no per-instance overrides of other fields).
  Selecting an instance shows the prefab's fields with "Edit prefab", which changes every instance
  (one undo step), and "Unlink", which turns it into a plain entity. The scene file stores
  instances as their prefab name plus position, so a prefab change reaches every scene.
- **Spawn**: `prefab.spawn(name, overrides)` from script (section 1).

### 7. Systems and collision handlers

The Systems panel lists the project's systems (from `--describe`) and their files. It has:
- **New system**: name → `systems/<name>.pg` from a template (`createSystem(name)` with `onInit`,
  `onDelta`, one `onEvent`, as function handlers), added to `scripts:`, opened in the external
  editor.
- **New collision handler**: two component names (Ball, Brick) → `systems/<a>_<b>.pg` holding the
  script collision registration the runner adds (runner spec, section 2) with an empty handler;
  filters are "has component X". Added to `scripts:`.
- **Open**: launches the external editor (my call: a command set in preferences, default
  `xdg-open`, with `{file}` and `{line}` placeholders so `code -g {file}:{line}` works).

### 8. Play and Stop

Play saves the project to a temporary copy of the open scene and runs **`columba` as a child
process** on the project, with that scene as the start scene and `--fps` (a runner flag showing
the frame time). Its output goes to the Log panel. Stop, or closing the game's window, ends it.

My call, a departure from what I first proposed (Play inside the editor's window): the engine has
no whole-world snapshot (`/src/Engine/ECS/entitysystem.cpp:165-170` is a Todo), so restoring the
scene after an in-process run means building one; a child process needs none, since the edited
scene never changes. It also runs the project exactly as `columba` does (the first anti-goal), a
crash in a game script cannot take the editor down, and the game keeps the runner's hot reload
while playing. The cost: Play opens a second window, and live state cannot be inspected (a
non-goal for v1).

### 9. Extensions

**What an extension is.** A folder with a `main.pg` and whatever it needs, written like a runner
program. Loaded from three places, in order: built-in (next to the editor binary, e.g. grid
fill, the templates), user (`~/.config/columba/extensions/`), project (`<project>/extensions/`).
Each extension runs in the editor's ECS, under the same rules as a runner program (state in
components and `sysData`, handlers isolated). A failing extension logs its error to the Log panel
and is skipped; the editor keeps running.

**Lifecycle** (my call). Each extension gets an implicit system named after its folder. Functions
given to `editor.*` (menu items, tools, drawers, commands) run as that system's function handlers:
in its hook VM, with its `sysData`, under the runner's isolation rules. `editor.*` calls are made at
the top level of the extension's `main.pg`. Registrations are entities with components
(`EditorMenuItem`, `EditorTool`, …) owned by the extension, so the ECS sees them. Saving an
extension file **restarts** that extension: its systems, its registration entities and its
`sysData` are removed and its `main.pg` runs again (the runner's F5, scoped to one extension),
because a keep-the-state reload would not re-run the top-level registrations. Editor state the
extension changed through undoable edits stays. The editor watches the extension folders itself
(the runner's folder watch is part of the parked 3b).

**Editor state as components and events**, so an extension is an ordinary system:
- components: `Selected` on the selected scene entity, `EditorCamera`, `PrefabInstance`,
  `SceneElement`;
- events: `SelectionChanged`, `ProjectOpened`, `SceneOpened`, `SceneSaved`, `AssetAdded`,
  `PlayStarted`, `PlayStopped`, `EditorCommand{name}`.

**The `editor` module.**
- Undoable edits, so an extension's change is undone like any other: `editor.createEntity(table)`,
  `editor.removeEntity(e)`, `editor.setField(e, comp, key, value)`,
  `editor.placePrefab(name, x, y)`, `editor.group(label, fun)` (one undo step).
- UI: `editor.addMenuItem("Tools/Fill grid", fun)`, `editor.addPanel(name, slot, tree)` with
  `slot` one of `bottom`, `left`, `right` (the widget tree is the runner's table form of a prefab
  tree), `editor.addInspectorDrawer("Velocity", fun(view, entity))` (plugs into the inspector's
  existing `registerCustomDrawer`), `editor.addTool(name, icon, {onPress, onDrag, onRelease})` for
  the scene view toolbar, `editor.addProjectTemplate(name, folder)`.
- Commands and keys: `editor.addCommand(name, fun)`; keys are bound to command names in a keymap
  file (built-in defaults, overridden by `~/.config/columba/keys.json`). The editor's own actions
  are commands too, so a user can rebind them.
- Project: `editor.project()` (path, name, assets, components), `editor.selection()`.
- Look: the existing `theme` module and `/res/editor/theme.json`; a user theme overrides it.

**Grid fill**, built-in, as an extension: a tool with a small panel (prefab, rows, columns,
spacing x/y); press-drag in the view sets the origin and previews the grid; release places the
instances in one `editor.group`.

## Phases

1. **Project and scene.** `project.json` read by the runner and the editor; `scene` module;
   scene save/load fixes (id remap, script components, collision, extension, the two bugs); start
   screen and New/Open; editor camera, game frame, grid snap, duplicate, delete; one undo history
   covering every edit; Assets panel. Exit: a scene with sprites made in the editor runs under
   `columba` and looks the same.
2. **Components, prefabs, systems, Play.** Script components and Collision in the inspector;
   New component; `columba --describe`; prefabs and `prefab.spawn`; Systems panel, new system,
   new collision handler, external editor; Play/Stop with `--fps`. Exit: block breaker made from
   Empty.
3. **Extensions.** `editor` module, editor events and components, extension loading and reload,
   keymap, panels, tools, drawers, templates; grid fill rewritten as an extension. Exit: boids made
   from Empty; grid fill works as an extension.
4. **Ship.** Both projects as templates; the existing editor's dead code removed; a short guide
   (`/docs/EDITOR.md`) covering projects and writing an extension.

## Open with the runner

Also for editor phase 1, found still open in the runner on 2026-11-30:
- `attachComp` with a component name no system owns crashes (a StandardComponent with no owner;
  `/src/Engine/Compiler/componentattach.cpp:34`). `project.json`'s data components get an owner
  system from the runner, and the unowned attach becomes an error instead of a crash.
- `attachComp("Collision", ...)` takes `layerId` and `scale` only and checks layer 0
  (`/src/Engine/2D/collisionsystem.cpp:827-859`); it gains the checked layers, as the inspector
  edits them.

The runner spec does not cover these; editor phase 1 builds them:
- `project.json` read at start (section 1), including `components:` and `scripts:`;
- `scene.load` and `prefab.spawn` modules;
- `columba --describe`, `--fps` and `--fresh`, and a saved state taking the place of the start
  scene;
- `columba <folder>` as well as `columba <main.pg>`;
- the start scene given on the command line (for Play).

## Left to the builder

- Exact names and shapes in `project.json`, the `editor` module and the `--describe` JSON.
- How the inspector reads a script component's fields (proxy metadata registered per runtime name,
  or a direct fallback).
- How undo commands are stored and how `editor.group` nests.
- How the external editor command handles platforms other than Linux.
- Test layout: scene round-trips, prefab spawn and `project.json` reading in `t1`; editor commands
  (undo of every edit kind) as headless tests; the two acceptance projects as runs under `columba`
  where possible.
