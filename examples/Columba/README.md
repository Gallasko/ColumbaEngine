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

The systems' hooks are files of their own, and their paths are relative to `main.pg`. They share state through components, and each system keeps its own state in `sysData`.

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
