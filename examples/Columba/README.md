# columba

`columba` runs a PgScript program in a window: `columba path/to/main.pg`. Write the program in PgScript, with no C++ and no CMake. It gets the engine's ECS, renderer and input.

```
usage: columba [options] <main.pg>
  --width W --height H   window size (default 1280x720)
  -O0 -O1 -O2 -O3        script optimization level
  --no-watch             do not reload changed scripts
  --quit-after S         close the window after S seconds
```

`columba` exits with code 1 if:
- the script cannot be opened,
- its engine files cannot be found,
- or `main.pg` fails to compile or to run.

Bad options give exit code 2.

## Build and layout

Build the `Columba` target, for example with `make Columba` in `/release`. The build makes a folder that runs from anywhere:

```
columba/
  columba            the binary
  res/               its boot scripts, None.png, the default font (Inter, OFL)
  shader/            the engine's shaders
```

The binary looks for its engine files (`res/logManager.pg`, its font `res/font/Inter_24pt-Regular.ttf` and `shader/`) next to itself first, then in the current directory. It holds none of the repo's game textures, so a program only sees the textures it loads itself.

## Writing a program

`main.pg` runs once, when the window opens. It:
- loads the program's assets,
- declares its systems with `createSystem`,
- makes its first entities.

A system's hooks are files of their own, with paths relative to `main.pg`, or functions written in the program. Systems share state through components, and each system keeps its own state in `sysData`.

**Handlers as functions.** Each hook of `createSystem` takes a script path or a function: `onInit`, `onLoad`, `onExecute`, `onDelta`, `onEvent(name, handler)` and `onProcessEvent(name, handler)`.

```
var squares = createSystem("Squares")
squares.ownComponent("Square", "vx", 120.0, "vy", 90.0)
squares.onInit(fun() { sysData.frames = 0 })
squares.onDelta(fun() { sysData.frames = sysData.frames + 1 })
squares.onEvent("OnMouseClick", fun() { addSquare(event.values.x, event.values.y) })
squares.build()
```

A handler function runs as a hook file does, isolated in the system's own VM:
- it sees the hook globals (`sysData`, `event`, `deltaTime`, `sys`);
- it sees the top-level functions, `const`s and imports of the file it is written in;
- it does not see that file's variables.

If a handler uses one of those variables, `build()` stops the program with an error that names the variable. A function that captures a local of the function around it is refused the same way. A named top-level function works too: `onDelta(move)`. Until hot reload covers function handlers, a change to the file they are written in needs a restart.

**Component defaults.** `ownComponent(name, key, value, ...)` gives a component the values it is not attached with. A value passed to `attachComp` wins over the default.

**Saving.** A system's `sysData` is saved in `save/` next to the program and loaded on the next run:
1. `onInit` runs first;
2. the saved values are put over what it set;
3. `onLoad` runs, but only if something was loaded.

`noSave()` on the builder turns this off for a system. Components are not saved this way: they belong to entities.

**Collisions.** `onCollision("Ball", "Wall", handler)` runs `handler` (a path or a function) on each contact between an entity holding `Ball` and one holding `Wall`. The entities are the globals `ent1` (the `Ball` one) and `ent2`. Both names must be components a system owns.

**Paths.** Every path a program uses resolves from the folder of `main.pg`: textures, hook scripts, files, imports. `columba` changes into that folder before the program starts, so a program's `save/` folder and the `.pgc` files compiled from its scripts also land there.

**Hot reload.** On desktop builds a hook file that changes on disk is reloaded while the program runs. `--no-watch` turns this off.

**Modules.** Every script of a program, `main.pg` and every hook, can import these:

| Module | What it does |
|---|---|
| `ecs` | `createEntity`, `getEntity`, `getEntities`, `attachComp`, `sendEvent`, `createSystem` |
| `renderer` | `loadTexture`, `loadAtlasTexture`, `loadShader` |
| `texture` | `createTexture(name, w, h)` |
| `ui` | `createText` |
| `input` | `isKeyPressed`, `isKeyReleased`, `isKeyGrabbed`, `KEY_*` |
| `log` | log filters |
| `theme` | the UI theme |
| `math`, `algorithm`, `string`, `random` | the usual |
| `file`, `json` | read and write files, parse and write JSON |
| `os` | run commands, list folders, the environment (desktop only) |

**Loading assets.** Load textures and shaders in `main.pg`, before the program runs. A `loadTexture` or `loadAtlasTexture` from a system's hook is done by the next frame, because hooks do not run on the drawing thread. A `loadShader` from a hook is refused.

**Drawing a shape.** A shape needs a `Position`, a `Viewport` and the shape itself:

```
var square = createEntity()
square.attachComp("Position", "x", 100, "y", 100, "width", 60, "height", 60)
square.attachComp("Viewport")
square.attachComp("Simple2DObject", "shape", "Square", "colors", [230, 80, 70])
```

A colour is `[r, g, b]`, `[r, g, b, a]` or `{x: r, y: g, z: b, w: a}`, each part from 0 to 255.

**Drawing a texture.** Use the same three steps, with the name the texture was loaded under:

```
var image = createEntity()
image.attachComp("Position", "x", 400, "y", 300, "width", 32, "height", 32)
image.attachComp("Viewport")
image.attachComp("Texture2D", "textureName", "pointer")
```

Attach the `Position` before the shape or the texture. An entity made first and moved afterwards is drawn at (0, 0) for its first frame.

## Samples

`samples/hooks/` shows a system with one file per hook:
- five squares bounce around the window,
- a click adds a square and a pointer image,
- holding Space freezes them.

Run it with `columba examples/Columba/samples/hooks/main.pg`.

`samples/inline/` is the same program in one file, with function handlers:
- a component with defaults,
- a click counter kept in `sysData` and saved from one run to the next,
- a text label showing the count.
