# columba

`columba` runs a PgScript program in a window: `columba path/to/main.pg`. Write the program in PgScript, with no C++ and no CMake. It gets the engine's ECS, renderer and input.

```
usage: columba [options] <main.pg | program folder> [program arguments]
  --width W --height H   window size (default 1280x720)
  -O0 -O1 -O2 -O3        script optimization level
  --no-watch             do not reload scripts when they change (cannot be used with an export)
  --export OUT           export the program as a desktop folder OUT, with its natives compiled to C++
  --export-web OUT       export the program as a web page in the folder OUT, with its natives compiled to wasm
  --target T             with --export: the system of the folder, linux or windows (default: this system)
  --prebuilt             with --export or --export-web: use the prebuilt runner of runners/<target>, no C++ toolchain
  --no-threads           with --export-web: build a page without threads, which works on any host and in any frame
  --temp DIR             with --export or --export-web: keep the intermediate files in DIR
  --verbose              with --export or --export-web: print each step with its duration and the command it ran
  --quit-after S         close the window after S seconds (cannot be used with an export)
Given a folder, columba runs the main.pg in it with the project.sz in it; either file may be missing, but not both. Given a .pg file, columba runs it with the project.sz in the same folder, if there is one.
--export and --export-web cannot be used together, and an export takes no program arguments.
```

Options go before the program. Everything after `main.pg` (or the program folder) is passed to the program as its arguments.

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

**Hot reload.** On desktop builds a hook file that changes on disk is reloaded while the program runs. `--no-watch` turns this off. A change to `main.pg`, or to a file holding handler functions, needs a restart for now (see `TODO.md`).

**Arguments.** The words after `main.pg` on the command line are the program's, in the list `args`: `columba main.pg atlas.png 16 16` gives `["atlas.png", "16", "16"]`. Runner options go before `main.pg`; after it, `--width` is an argument like any other. A relative path given there is relative to where `columba` was started, which `main.pg` reads as `launchFolder`. Hooks don't see `args`; `main.pg` hands on what a system needs, through a component.

**Images and grid atlases.** `imageSize(path)` gives an image's `{width, height}`. `loadGridAtlas(name, path, frameWidth, frameHeight)` cuts an image into frames named `"<name>.<i>"`, row by row, for a `Texture2D`'s `textureName`, and gives `{columns, rows, count}`. A frame larger than the image is an error. Load atlases in `main.pg`, before the program runs: one loaded from a hook is added by the next frame, and a texture made from it before then draws nothing.

**Modules.** Every script of a program, `main.pg` and every hook, can import these:

| Module | What it does |
|---|---|
| `ecs` | `createEntity`, `getEntity`, `getEntities`, `attachComp`, `sendEvent`, `createSystem` |
| `renderer` | `loadTexture`, `loadAtlasTexture`, `loadGridAtlas`, `imageSize`, `loadShader` |
| `texture` | `createTexture(name, w, h)` |
| `ui` | `createText`, `loadFont`, `buildTree`, `find` |
| `input` | `isKeyPressed`, `isKeyReleased`, `isKeyGrabbed`, `KEY_*`, `mousePosition`, `isMouseDown`, `MOUSE_*` |
| `window` | `setTitle`, `setSize`, `setClearColor`, `size`, `timings`, `clockMs` |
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

**Changing a component.** An entity's table holds its components, and a field set on one changes the component:

```
var label = find(root, "title")
label["TTFText"].text = "Saved"
label["TTFText"].colors = [255, 220, 120]
label["PositionComponent"].x = 40
```

Keep the entity in a `var` first: `getEntity(id)["TTFText"].text = "x"` on the table a call has just made crashes.

**The mouse.** `mousePosition()` gives `{x, y}` in window pixels, from the top-left corner. `isMouseDown(MOUSE_LEFT)` is true while the button is held (`MOUSE_MIDDLE`, `MOUSE_RIGHT` too). A click is also the event `OnMouseClick` (`event.values.x`, `event.values.y`), and the wheel is the event `OnSDLMouseWheel` (`event.values.x`, `event.values.y`).

**Fonts.** `columba` loads one font under the name `"default"`. `loadFont(path, name, size)` adds one (`size` is the glyphs' pixel size, 48 if left out); texts then give `name` as their font. Load fonts in `main.pg` or in an `onEvent` handler, which runs while no other system does. From `onDelta`, `onExecute` or `onProcessEvent` it is an error.

```
import "ui"
loadFont("fonts/Mono.ttf", "mono", 32)
createText("mono", "Score 0", 20, 20)
```

**Widget trees.** `buildTree(table)` builds panels, texts, buttons and lists from one table, and gives the root's entity:

```
var root = buildTree({kind: "Panel", x: 20, y: 30, width: 220, height: 140,
    flow: "vertical", padding: 10, spacing: 8,
    children: [{kind: "Text", name: "title", text: "Tiles"},
               {kind: "Button", name: "save", text: "Save", scale: 0.5}]})

var title = find(root, "title")
```

A node is a table:
- `kind` says what it is (below);
- `name` lets `find(root, name)` reach it, anywhere in the tree (`none` if no node has the name);
- `children` is a list of nodes;
- `flow: "vertical"` or `"horizontal"` stacks the children inside the node, with `padding` around them and `spacing` between them. Without a flow a child sits at its own `x`, `y` in window pixels, not inside its parent;
- every other key is a setting of the kind.

| Kind | What it is | Settings |
|---|---|---|
| `Panel` | a backdrop | `width`, `height`, `r`, `g`, `b`, `a`, `z` |
| `Text` | a text | `text`, `font` (`"default"`), `scale`, `r`, `g`, `b`, `a`, `x`, `y`, `z` |
| `Shape2D` | a square or a circle (`shape`) | `width`, `height`, `r`, `g`, `b`, `a` |
| `Texture` | a loaded texture (`texture`) | `width`, `height` |
| `TitleBar` | a backdrop with a title at its top-left | `text`, `font` (`"default"`), `width`, `height`, `padding` |
| `Button` | a backdrop with its text centred | `text`, `font` (`"default"`), `scale`, `width` (120), `height` (36), `r`, `g`, `b`, `a`, `textR`, `textG`, `textB`, `textA`, `event` |
| `Layout:Vertical`, `Layout:Horizontal` | a list its children are added to | `width`, `height`, `spacing`, `scrollable` |

A click on a button sends the event `OnButton` (or the button's `event`), with the button's `name`:

```
var tools = createSystem("Tools")
tools.onEvent("OnButton", fun() {
    if (event.values.name == "save") { sysData.saves = sysData.saves + 1 }
})
tools.build()
```

A tree with a mistake builds nothing: the error names each bad node, as `tree.children[2]: a node must be a map`. A node needs a `kind`. A text that names no `font` gets `"default"`.

Build trees in `main.pg` or in an `onEvent` handler: their nodes exist at once, so `find` reaches them. From `onDelta`, `onExecute` or `onProcessEvent`, where systems run side by side, `buildTree` is an error. To show a panel later, send an event and build it in that event's handler.

**The window.** `setTitle(text)`, `setSize(width, height)` and `setClearColor(r, g, b)` (0 to 255, the colour behind everything) change the window at its next frame. `size()` gives `{width, height}`, what the window has now: a size asked for shows there from the next frame. `--width` and `--height` set the size it opens with.

**Timings.** The ECS runs its passes on threads of its own, and the window draws on the main thread what the last finished pass made. `timings()` tells how the last second went, measured by the engine:

| Field | What it is |
|---|---|
| `framesPerSecond` | frames the window drew |
| `picturesPerSecond` | of them, those that showed something new from the ECS |
| `drawMs` | a frame's drawing calls, on average |
| `passesPerSecond` | passes of the ECS |
| `passMs`, `passMaxMs` | a pass, on average and the longest |

An `onDelta` hook runs in a pass only when time has passed since its last run, so the passes between are short: when one is, `passMaxMs` is closer to a pass that ran it than `passMs` is.

**A clock.** `clockMs()` reads a steady clock in milliseconds, on the desktop and the web: take two reads and subtract them to time a piece of a script. Browsers round it to about 0.1 ms.

## Desktop

`columba --export <out> path/to/main.pg` writes the program as a folder that runs it on Linux or Windows, with no `columba` beside it. The folder is for the system `columba` runs on; `--target linux` or `--target windows` picks the other one:

```
<out>/
  <name>        the executable: the program folder's name (the project's for a project without main.pg), <name>.exe on Windows
  res/ shader/  the engine's files
  program/      the program's bytecode and its other files, no source; its saves in program/save/
```

- **Natives as C++.** Each `native fun` the C++ writer handles is compiled and linked into the executable; the others run as bytecode, and the export's last lines name them. Its console says what became of each (`native fun 'flockStep': C++`). An export with a prebuilt runner (below) runs every `native fun` as bytecode.
- **Bytecode, no source,** as on the web: every script and the hook program of every function that can be a handler are compiled by the export. Unlike a page, a desktop program may import `os`.
- **Runs from anywhere:** `<out>/<name>`, or double-clicked. Its command line is the program's `args`; `launchFolder` is the folder it was started from.
- **Runs on any recent Linux** of the same architecture: the C++ runtime, SDL, freetype, GLEW, libpng and zlib are inside the executable. It takes from the system only glibc, OpenGL (GLVND) and X11, and needs a glibc as new as the build machine's or newer.
- **Runs on any 64-bit Windows** when exported from a MinGW-w64 `columba`: everything is linked statically (MinGW's C++ runtime and winpthread too), so the folder holds no DLL; the executable takes only Windows' own (OpenGL32, GDI32, WinMM...). It is a console program: its window comes with a console showing its log.
- **Saves survive a re-export:** exporting the same program over `<out>` keeps `program/save/`. Another program's saves go with the old folder.
- **Built with this tree's toolchain:** `make Columba` builds what an export links (`ColumbaDesktopRunner`) and its record. An export after an engine change is refused until `make ColumbaDesktopRunner` (or `make Columba`) runs again. `libpng16.a` and `libz.a` must be installed (`apt install libpng-dev zlib1g-dev`); on Windows MinGW's static `libpng.a` and `libz.a` (MSYS2: `pacman -S mingw-w64-x86_64-libpng mingw-w64-x86_64-zlib`). An MSVC build writes no record.
- **Closing it from a script:** `COLUMBA_QUIT_AFTER=S` in the environment closes its window after S seconds, as `--quit-after` does for `columba`, saves written.
- **Prebuilt runners.** Without this tree's toolchain for the target (a Windows folder from Linux, a Linux folder from Windows, a downloaded `columba`), or with `--prebuilt`, the export copies the finished runner of `runners/linux/` or `runners/windows/` beside `columba` and puts the program's bytecode and `program/program.sz` with it: nothing is compiled. `make ColumbaRunners` lays out this system's runner in `columba/runners/` (the cache setting `COLUMBA_RUNNERS_DIR`); the other system's comes from a build on that system. An export refuses runners of another build identity (the sources of the bytecode), or a missing one, and says how to get the right ones.
- **A Linux export made on Windows** is written as `<out>.tar.gz` holding the folder, since NTFS and `.zip` do not keep the executable bit: unpack it on Linux with `tar xzf`.
- **Linux and Windows only for now:** a `columba` built on another system refuses `--export`.

## Web

`columba --export-web <out> path/to/main.pg` writes the program as a web page: the folder `<out>` with `index.html`, `columba.js`, `columba.wasm` and `columba.data`. Serve that folder as it is.

- **Natives as wasm.** Each `native fun` the C++ writer handles, in `main.pg`, a hook file or a module, is compiled to wasm and linked with the runner. The others run as bytecode, and the export's last lines name each one and why.
- **Bytecode, no source.** The export compiles every `.pg` of the program's folder, and the hook program of every function that can be a handler. The page holds that bytecode and the folder's other files: no `.pg` and no `.pgc` of the folder (the export makes its own), no `save/`, no hidden file or folder (`.git`, `.env`), no other export. The page compiles nothing when it starts. A handler function whose hook program does not compile stops the export; `--verbose` names each function that cannot be a handler (it uses a variable of its file).
- **Threads by default.** A threaded page needs a server that sends `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp`, and it cannot run inside another site's frame: put it on a page of its own (on the site, under `/demos/`). It says so, with an "Open in its own tab" link, when it is framed. For an article's `<iframe>`, export with `--no-threads`: that page runs on any static host and in any frame.
- **Build the web trees first.** The export compiles and links with what `/em` (threads) and `/em-nothreads` built: run `make ColumbaWebRunner` in the one you need (`cmake .` first after a change of `CMakeLists.txt`). An export after an engine change is refused until it is built again, and so is one from a `columba` built before the change (`make Columba`). The trees are the cache settings `COLUMBA_WEB_TREE` and `COLUMBA_WEB_NOTHREADS_TREE` of the tree `columba` was built in.
- **Prebuilt runners.** Without a web tree's record (a downloaded `columba`, or a tree that never built `ColumbaWebRunner`), or with `--prebuilt`, the export copies `columba.js`, `columba.wasm` and `columba.data` (the engine's files) from `runners/web/` (or `runners/web-nothreads/`) beside `columba`, and writes the program into `program.pack`, which the page loads before it starts: no emscripten is needed, and every `native fun` runs as bytecode. `make ColumbaWebRunners` in `/em` and `/em-nothreads` lays them out in `/release/columba/runners/` (the cache setting `COLUMBA_RUNNERS_DIR`).
- **Saves.** Each exported program saves in `/save/<out's name>/` of the site's storage, apart from the other programs of the site. The threaded page keeps them in the browser's OPFS, the page without threads in IndexedDB. The engine saves when the page is hidden or closed. In IndexedDB, a save made while the page closes may be lost.
- **Not on the web:** the `os` module (an import of it is refused at export), an import from outside the program's folder (refused), hot reload, and `args` (empty; `launchFolder` is `/program`).
- **`?info`** at the end of the page's address prints what became of each native fun on the browser's console (`native fun 'shade': C++`).

`samples/natives/` is the proving program, and `web/check.mjs` checks its two exports in headless Chrome (run it where `playwright-core` is installed):

```
columba --export-web /tmp/natives-web examples/Columba/samples/natives
columba --export-web /tmp/natives-web-nt --no-threads examples/Columba/samples/natives
node examples/Columba/web/check.mjs /tmp/natives-web /tmp/natives-web-nt
```

## Download

A release of the repository carries `columba` for Linux and Windows, `columba-<version>-linux-x86_64.tar.gz` and `columba-<version>-windows-x86_64.zip`. Each unpacks to one folder:

```
columba/
  columba            columba.exe on Windows
  res/  shader/      its engine files
  runners/           linux/, windows/, web/, web-nothreads/: the prebuilt runner of each target
  README.md          run, export, the targets (examples/Columba/download/README.md)
```

A downloaded `columba` runs programs as the built one does, and exports to the four targets from either system with the prebuilt runners only: every `native fun` runs as bytecode. Keep `runners/` with the `columba` it came with.

The folder is made by a release build, whose `columba` holds no path of the tree it was built in and always exports with its runners:

```
cmake -S . -B rel -DCMAKE_BUILD_TYPE=Release -DCOLUMBA_RELEASE=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_HARFBUZZ=ON
cmake --build rel --target ColumbaDownload -- -j4
```

`make ColumbaDownload` lays out `rel/download/columba/` with this system's runner (it runs `ColumbaRunners` first) and whatever other runners `COLUMBA_RUNNERS_DIR` holds; the release job adds the other system's and the web's before it archives the folder.

## Projects

A project is a folder the editor (`ColumbaEngineEditor`) makes and `columba` runs: `columba path/to/project`.

```
mygame/
  project.sz     name, window, first scene, assets, data components, scripts
  main.pg        optional
  scenes/        main.sz ...
  assets/        images and fonts
  systems/       scripts
```

`project.sz` is in the engine's own format. It holds:
- `name`, and the window: `width`, `height`, `title` (the name when empty), `clearR`/`clearG`/`clearB`;
- `scene`: the scene loaded at start, a file of `scenes/` without its `.sz`;
- `assets`: each a `name`, a `path`, a `kind` (`texture`, `atlas` with its `atlas` description, or `font` with its `size`), loaded under its name;
- `components`: data components with the defaults of their fields, owned by a system named "Project components";
- `scripts`: files run after `main.pg`, in order.

At start `columba` applies the window and loads the assets, declares the components, runs `main.pg` (if there is one) then each of `scripts`, then loads the scene. `--width` and `--height` win over the project's size. A `project.sz` with a mistake opens no window: `columba` lists each problem and exits 1.

From a script, `import "scene"` then `load("level2")` loads `scenes/level2.sz` in place of the scene that stands.

`samples/project/` was made with the editor's code (`test/editor/sample.cc` writes it again with `EDITOR_SAMPLE_OUT` set): three sprites, a shape and a text.

## Samples

`samples/hooks/` shows a system with one file per hook:
- five squares bounce around the window,
- a click adds a square and a pointer image,
- holding Space freezes them.

Run it with `columba examples/Columba/samples/hooks/main.pg`.

`samples/project/` is a project folder made with the editor, with no script: `columba --quit-after 3 examples/Columba/samples/project`.

`samples/inline/` is the same program in one file, with function handlers:
- a component with defaults,
- a click counter kept in `sysData` and saved from one run to the next,
- a text label showing the count.

`samples/boids/` is a flock flying by separation, alignment and cohesion:
- a boid finds its neighbours through a grid written in the script (`flock.pg`), not an engine query;
- a click adds a flock of 50;
- the count and the window's `timings()` show at the top left.

It starts with 2,000 boids. On the machine it was written on a step of the flock takes about 11 to 14 ms at that count. `examples/BoidsCpp` is the same sample in C++, built as `boids-cpp` next to `columba`, for comparison: its step takes about 1.5 ms at that count.

`samples/boids-native/` is the same flock with its neighbour loop as a `native fun`, `flockStep` in its `flock.pg`. `step()` reads the boids into typed lists, `flockStep` moves them, and `step()` writes them back. On the desktop it runs as bytecode. Exported with `--export-web`, `flockStep` runs as wasm. In headless Chrome (threads, software GL), the pass that steps the flock took about half the time of `samples/boids`' at 500 and at 2,000 boids (66 ms down to 33 ms at 2,000). The reading and writing back of the components stay interpreted.

`samples/tiles/` is a grid editor:
- hold the left button over the grid to paint;
- the palette's buttons pick the tile;
- the map is saved by the engine (the system's `sysData`) and comes back on the next run;
- `E` writes it to `map.json` next to `main.pg`.

`samples/natives/` shows `native fun`s, the sample of the Web section:
- a grid of cells whose colour a hook file recomputes with `shade()`, a native fun of that file;
- the cells breathe with `pulse()`, a native fun of `main.pg` called from a handler function;
- `named()` stays interpreted (an import inside a function);
- the passes are counted in `sysData`, saved from one run to the next.

`samples/atlas/` is a frame picker for grid atlases, the engine's AtlasPicker tool written in PgScript: `columba examples/Columba/samples/atlas/main.pg sheet.png 16 16`. The sheet is shown as a grid of frames, and a click shows a frame's id (the `<id>` of `"atlas.<id>"`), its column and its row.
