# `columba main.pg`: a runner that makes PgScript a language people pick

Date: 2026-11-20. Status: design, awaiting approval.

## Why

Inside ColumbaEngine, PgScript is already the obvious choice. Outside it, nobody has a reason to
pick it over Lua. The author wants outside users: every program someone else writes is new input
for the language and new ground for the optimizer, the way the Advent of Code days have been.

PgScript's identity is "an embedded game language with an ECS, a renderer and UI built in, and fast
because of a static optimizer rather than a JIT, so it runs in WASM". Today that identity is locked
behind C++: to get a window, someone must write a `main.cpp`, build with CMake, register systems,
fonts and textures in C++. The Writer app shows it: its model is PgScript, but its whole window
(`/examples/Writer/ui/`) is C++ because a script could not build it.

The fix is a runner, like `love .` for Lua: `columba main.pg` opens a window and the scripts do
everything else. Lua does not ship an ECS or a renderer; LÖVE ships drawing but no ECS and no web
export from the same files.

The ECS is the identity, not a library next to it. A program's shared state lives in components,
and a system's own state in its `sysData`, never in loose script globals. In return a program gets
for free what a Lua program has to build: save and load, systems that can run in parallel, and hot
reload that swaps the code and keeps the state. The pitch: "write scripts, get a desktop app and a
web page, with an ECS, UI and an optimizing compiler included, and your state saved and reloaded
for you".

## Who it is for

1. **The author, first.** Tools that are today C++ (`/examples/AtlasPicker`), an HTML page
   (`/tools/profile_viewer.html`) or text-only (Chronicle stats, the solver) become PgScript
   programs. Dogfooding is how the missing pieces get found.
2. **A newcomer with an afternoon**, who has never seen the engine: a simulation with many things on
   screen (boids, particles, a cellular automaton), a small editor (tiles, levels, atlases), a puzzle
   visualizer. These are hot loops over many entities: the ECS and the optimizer both pay off, and
   they are exactly the programs the optimizer work needs.

## Success

- From any directory, `columba path/to/main.pg` opens a window and runs the program. No C++, no
  CMake, no `res/` in the current directory.
- **Everything a program needs can be done in PgScript**: systems, handlers, components, entities,
  textures, fonts, text, UI, input, collisions, saving. A program may be one file or many (the
  author's requirement is "no C++", not "one file").
- A small system can be written inline, its handlers as functions (lambdas), with no extra file.
- Edit and save a program file: the window runs the new code and keeps the program's state
  (native builds).
- Three sample programs ship with the runner and drive the API (see "Samples"). If a sample needs
  a C++ line, the runner is not done.
- Phase 4: the same program runs in a browser page, without a per-program C++ build.

## Goals, non-goals, anti-goals

Goals
- A `columba` binary, built from the engine on `pg::Engine`, that runs a `.pg` file.
- Every engine module a program needs reachable from every script of that program.
- Handlers given either as a file path (today) or as a function.
- Script-built systems as complete as C++ ones: component defaults, save and load.
- Paths in a program resolve from the program's own folder.
- Phase 4: a generic web build that loads the user's program at runtime.

Non-goals (for this design)
- Replacing C++ games. Chronicle, GameDevJs2026 and the rest keep their C++ hosts.
- Removing file-per-hook systems. `onEvent("X", "file.pg")` keeps working unchanged.
- State shared through script globals across systems (see anti-goals).
- A package manager, a debugger, 3D, networking, audio beyond what already exists.
- A JIT.
- A browser playground with an editor. It is related (the Writer's project 6, live code boxes,
  needs a WASM VM too) and should reuse phase 4's web build, but it is its own project.
- Release packaging (zips, installers). The runner must have an installed layout that works
  (binary next to its engine files), but shipping it is later.

Anti-goals: it fails even if it works when
- the runner becomes a second engine: a parallel set of systems, components or loops that games
  do not share. Everything the runner adds must be an engine feature any host can use;
- a program's state can hide in a script VM where the ECS cannot save, reload or parallelize it;
- existing games or tests change behaviour;
- the language gets slower to make room for the API;
- a program needs the repo checked out to run.

## How it works

### 1. The runner binary

`/examples/Columba/` (my call on name and place), target `Columba`, output `columba`. Built on
`pg::Engine` with a setup function, like `/examples/BlockBreaker`, which is the prototype.

```
columba [options] <main.pg>
  --width W --height H     window size (default 1280x720; a script can also set it, see below)
  -O0..-O3                 as the CLI
  --no-watch               no hot reload
```

Setup creates, in addition to what `Window::initEngine` already does: `TTFTextSystem` with a
default font registered as `"default"`, `CollisionSystem` (`ecs.enableCollision()`), and on native
builds `ScriptWatcherSystem`. Then it makes a VM with every module (section 3) and runs `main.pg`
on it once. `main.pg` is the program's setup: it loads assets, declares systems and makes the
first entities, like BlockBreaker's `main.pg` today.

**Engine files.** The engine reads `res/logManager.pg`, `res/setupRenderer.pg`,
`res/sysRegister.pg`, `res/None.png` and `shader/` from the current directory. The runner must find
them next to its own executable instead, with the current directory as a fallback so the repo
build keeps working. This should be one engine-level "engine root" setting used by those reads,
not runner-only path rewriting.

The runner ships its own minimal engine set, not the repo's `/res` (38 MB, mostly game assets; my
call): the shaders, `None.png`, one default font, and its own `logManager.pg`,
`setupRenderer.pg` (shaders only, no game textures such as `"I"` or `"cursor"`) and
`sysRegister.pg`. The build copies them into the runner's output folder. A program sees no texture
names it did not load. The repo's `/res` and the games that use it are untouched. This set is also
what the phase 4 web build preloads, which keeps exports small.

**Program paths.** Every path a program passes (textures, fonts, files, hook scripts, imports)
resolves from the folder of `main.pg` unless absolute. Imports already resolve from the importing
file; the rest go through a "program root" the runner sets. Hosts that do not set it keep today's
behaviour (current directory).

### 2. Systems: the ECS model, finished, plus handler functions

The model stays the one the engine has: each system's hooks run in their own isolated VM; systems
share state through components; a system keeps its own state in `sysData`. Today that model has
three gaps that make it awkward from script. This design closes them.

**a. Handlers as functions.** Each builder method of `ecs.createSystem` (`onInit`, `onExecute`,
`onDelta`, `onEvent`, `onProcessEvent`) accepts a function as well as a path
(`/src/Engine/ECS/ecsnativemodule.h:185-299` rejects anything but a path today). A function handler
is isolated exactly like a hook file:
- it runs in the system's hook VM, not in the VM that ran `main.pg`;
- it sees the same globals a hook file sees today (`sys`, `sysData`, `deltaTime` for delta
  hooks, `event` for event hooks; my call: the same names, so moving a handler between a lambda
  and a file changes nothing), every module, and the top-level **functions, `const`s and imports**
  of the file that declared it;
- it does **not** see that file's variables. Reading or writing one is an error, at compile time
  where the compiler can tell, otherwise when `.build()` is called, saying to share through a
  component, or through `sysData` inside a system. A function that captures a local (an upvalue)
  is refused the same way.

```
import "ecs"
import "renderer"

renderer.loadTexture("ship", "ship.png")      // ship.png next to main.pg

fun spawn(x, y) {
    var e = ecs.createEntity()
    e.attachComp("Position", "x", x, "y", y, "width", 32, "height", 32)
    e.attachComp("Texture2D", "texture", "ship")
    e.attachComp("Velocity", "vx", 0, "vy", -120)
}

createSystem("Ships")
    .ownComponent("Velocity", "vx", 0, "vy", 0)
    .onInit(fun() {
        sysData.spawned = 0
    })
    .onDelta(fun() {
        for (var e : sys.getEntities("Velocity")) {
            e["Position"].y = e["Position"].y + e["Velocity"].vy * deltaTime / 1000
        }
    })
    .onEvent("OnMouseClick", fun() {
        spawn(event.values.x, event.values.y)          // a top-level function: allowed
        sysData.spawned = sysData.spawned + 1
    })
    .build()

// Larger systems keep their handlers in files, mixed freely:
createSystem("Score").onEvent("ShipLost", "score/lost.pg").build()
```

How the handler's code reaches the hook VM is left to the builder (compile the function with the
declaring file's top-level declarations as its own chunk, or load the declaring file in the hook VM
as a library of declarations and call the function), as long as the rules above hold and a hook VM
does not run the declaring file's top-level statements.

**b. The `sysData` nested-event bug.** A handler that sends an event handled by its own system
loses its `sysData` writes (memory note "StandardSystem sysData nested-event clobber";
BlockBreaker's `main.pg:20-25` works around it). With `sysData` as the place for a system's state,
this must be fixed, for hook files and function handlers alike, with a test where a handler sends
to its own system and both writes survive.

**c. Script-built systems save and have defaults.** `createSystem` passes no component defaults and
`saveLoadEnabled=false` (`/src/Engine/ECS/ecsnativemodule.h:380-381`). Script systems get:
- `ownComponent(name, key, default, ...)`, the defaults C++ `ownComponent` already supports;
- save and load of their components and `sysData`, on by default (my call), with the same file the
  engine's save manager writes, and a way to turn it off per system.

**Collision handlers from script.** Today only C++ `makeCollisionHandleScript` registers them.
Script gets an equivalent taking a path or a function, under the same isolation rules.

Function handlers are an engine feature: a C++ game whose script calls `createSystem` gets them too.

### 3. Every module, everywhere

Every VM of a program (the setup VM and every hook VM) gets every module. Today it does not:
- `renderer` (`loadTexture`, `loadAtlasTexture`, `loadShader`) exists only on the window VM.
- `input` is added by `setupVm` only if a `MouseClickSystem` exists then, so the window VM lacks it
  (`/src/Engine/ECS/entitysystem_full.cpp:44-55`).
- `log` only on the window VM; `theme` only in the editor.
- `os` and the JSON library are compiled only into the CLI and test binaries.

The fix: register these through `ecs.registerCustomVmModule` (or an equivalent) once the systems
they need exist, so every VM made afterwards has them. `os` comes into the runner (desktop only; on
the web it is absent, not stubbed).

Additions needed by the samples (the minimum; the builder may name them):
- `input`: mouse position, mouse button held, and the wheel.
- `renderer` (or `ui`): load a font file under a name.
- `ui`: text that can be changed after it is made (`updateText`, colour, position are commented
  out in `/src/Engine/UI/uimodule.h`), and building a widget tree from a table, the same tree
  `loadNodeSpec`/`buildTree` build from YAML today (`/docs/PREFAB_TREES.md`), so a program can
  have buttons, lists and layouts.
- Window: title, size and clear colour settable from the script.

Bugs to fix on the way: `Simple2DObject`'s attach handler ignores colours
(`/src/Engine/Components/generated/Simple2DObject.serialization.cpp:13-49`); the module-level
`ecs.attachComp` always makes a StandardComponent and bypasses the attach registry that
`entity.attachComp` uses.

### 4. Hot reload keeps the state

On a change to a program file (native builds), the code is swapped and the state stays (my call,
made possible by the model in section 2):
- a changed hook file or a file declaring function handlers: the affected handlers get the new
  code; components, entities and `sysData` are kept. Hook files already reload this way through
  `ScriptRegistry`;
- a changed `main.pg`: its systems are matched by name; a kept system gets its new handlers and
  keeps its `sysData`; a new system is added; a system no longer declared is removed. `main.pg`'s
  other statements (asset loads, first entities) are not run again;
- `columba` prints a line for each reload; a file that fails to compile leaves the old code running
  and prints the error;
- a key (my call: F5) restarts the program from scratch: every program system and entity removed,
  `main.pg` run again.

### 5. Samples

Shipped in `/examples/Columba/samples/`, each a folder with its scripts and assets. They are the
API's tests:
- **boids**: entities moving with separation/alignment/cohesion, a click adds a flock, the frame
  time shown as text. Neighbours are found with a grid (spatial hash) written in the script, no
  engine-side query (my call: the sample is meant to show the language). The count is as many as
  hold 60 fps on the author's machine, aiming for 2,000; where it falls short, the profile becomes
  an optimizer target, not a reason to move the work into C++. Shows the ECS and the optimizer.
- **tiles**: a grid editor; click paints, a palette of buttons picks the tile, the map is saved by
  the engine's save and comes back on start, and `E` exports it as JSON next to the program. Shows
  UI, input, save and files.
- **atlas**: `/examples/AtlasPicker` rewritten in PgScript. Shows that a real tool needs no C++.

### 6. Web (phase 4)

One generic web build of the runner (no-threads, like Chronicle's site build) with the engine files
preloaded, and the program supplied at runtime: the page writes the program's folder into the
in-memory file system before start (`FORCE_FILESYSTEM` already exposes `FS`), then the runner runs
`main.pg` from it. An export command (a PgScript tool, per the self-hosting rule) copies the
generic build and packs the program's folder next to it, giving a folder that any static host
serves. Nothing in the repo loads files at runtime on the web today; proving that `.pgc` writes and
imports work on the in-memory file system is the first step of this phase.

## Phases

1. Runner binary, engine root and minimal engine set, program root, every module everywhere, the
   two bugs. Exit test: a small file-per-hook program in `/examples/Columba/samples/hooks/`, its
   hook paths relative to its `main.pg`, runs under `columba` from any directory. BlockBreaker is
   not the test (its paths are repo-relative, its collisions are registered in C++ and it uses the
   repo's `"I"` texture); it and its host stay as they are (my call).
2. The ECS model finished: function handlers, the `sysData` fix, component defaults and save for
   script systems, collision handlers from script.
3. Input, font, text and widget-tree additions; window settings; hot reload keeping state; the
   three samples.
4. Web build and export.

Phases 1-3 are the runner; 4 can wait for the author's go-ahead.

## Constraints

- Work on the `Chronicle` branch in this tree; parallel sessions share it (no stash, no whole-file
  rewrites of shared files).
- Tools and code generation in PgScript, never Python.
- The author runs builds and tests (`make <target>` without `-j`) unless they say otherwise.
- `test_compiler`, `t1` and `test_chronicle` keep passing; the VM's benchmark numbers do not regress.

## Left to the builder

- Exact names of new module functions and options, and the shape of the widget-tree table (mirror
  the YAML spec where possible).
- How the engine root is found (executable path per platform).
- How a function handler's code reaches its hook VM (section 2a).
- How the `sysData` bug is fixed (merge the writes, or queue the nested event until the sending
  handler returns), as long as the test in 2b passes.
- How reload matches and swaps handlers.
- Test layout: VM-level tests in `test_compiler`, system tests in `t1`, runner tests as headless
  runs of the samples where possible.
