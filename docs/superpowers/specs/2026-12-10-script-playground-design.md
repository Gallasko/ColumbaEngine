# Script playground: write PgScript in the browser, run it, see it

Date: 2026-12-10
Branch: `dev` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

The author wants a page on their site where someone meeting PgScript for the first time writes a script
and runs it, with nothing to install. The bar for that first visit (the author's words): make a simple
calculation, or render a square on the canvas.

Today no page compiles PgScript: `columba --export-web` ships bytecode only
([web export design](2026-12-08-columba-web-export-design.md)). The runner's design set a browser
playground aside as its own project ([runner design](2026-11-20-pgscript-runner-design.md), "A browser
playground with an editor"). This is that project, kept small.

## What the visitor sees

```
+-------------------------+------------------------+
| [Sample: v]      [Run]  |                        |
|  1 import "ecs"         |    the running         |
|  2 ...                  |    program (canvas)    |
|  3                      |                        |
|    plain text editor    +------------------------+
|    with line numbers    | Log                    |
|                         | > 42                   |
|                         | > line 3: Expect...    |
|                         | [Bytecode >] (closed)  |
+-------------------------+------------------------+
```

- **Left:** the editor. Plain text with line numbers, no syntax colouring. A sample picker and a Run button
  above it.
- **Right, top:** the canvas. A Columba program draws there (the ECS and the renderer).
- **Right, bottom:** the log. `print` output, compile errors and runtime errors, in the order they happen.
  This is the panel the visitor reads. Errors give the line.
- **Bytecode:** tucked away (the author's call). It is closed at first and opens on request (a tab or a
  collapsed section beside the log). It shows the O0 bytecode of the last run.

## Goals

1. **Run what is in the editor.** Run compiles the text at O0 and runs it as bytecode, as a Columba
   `main.pg`: the ECS, renderer, UI and input modules are there, and so is `print`.
2. **A fresh run each time** (the author's call). Every Run starts the program from nothing. Nothing from
   the run before is left: entities, systems, globals, saves.
3. **Errors reach the log.** A compile error shows its message and line. A runtime error shows its message
   and where it stopped. Today a web Release build compiles the logs out (`LOG_ERROR` is `_LOG_OFF` under
   `__EMSCRIPTEN__` in `/src/Engine/logger.h`), so the page shows only "main.pg failed to run". The
   playground fixes this for itself.
4. **Two starter samples** in the picker: a calculation that prints (no canvas use), and a square on the
   canvas (a few lines, as in `/examples/Columba/samples/inline/main.pg`: `createEntity`, `Position`,
   `Viewport`, `Simple2DObject` "Square"). The page opens on one of them, never on an empty editor.
5. **Runs anywhere on the site.** It uses the no-threads build, so no cross-origin isolation is needed.
6. **A runaway script does not take the page down, where the browser allows it** (the author's call,
   2026-12-10). The runner frame is a sandboxed `<iframe>` without `allow-same-origin`, so it has an
   opaque origin. Chrome puts such a frame in its own process, so a frozen frame (`while (true) {}` at the
   top level, or in `onDelta`) leaves the editor working, and Run throws the frame away. Firefox and Safari
   still run it on the page's thread. There, the page says that a frozen script needs a reload (shown
   ahead of time, near Run, for those browsers). Consequences: the frame cannot use IndexedDB (fine, the
   playground keeps no saves), and its requests for `columba.js`/`.wasm`/`.data` are cross-origin. The
   site must answer them with `Access-Control-Allow-Origin: *` (`/AstroTest/public/_headers`). Turned down:
   a step or time budget in the VM's dispatch loop (a guard in the hottest loop), and a just-a-note page.
7. **A runtime error stops the program** (the author's call, 2026-12-10). In `main.pg`'s top level this is
   already so (`requestClose` in `/examples/Columba/application.cpp`). In a handler (`onInit`, `onDelta`,
   `onEvent`...), `/src/Engine/ECS/system.cpp` (around lines 215-220, 250-255, 315-320) logs and carries
   on today, so an `onDelta` error would repeat every frame. The playground build stops the program at the
   first handler error instead: one error in the log, the canvas left on its last frame. This is behind a
   playground-only switch (a define or a runner option). The desktop and exported pages keep today's
   behaviour.

## Non-goals

- **Optimization levels and natives.** O0 only. `native fun` runs as bytecode, as everything else does.
  No O3, no wasm natives, no SSA or decoded dumps.
- **Syntax colouring, completion, a code-editor library.** Plain text, by the author's choice ("a simple
  text editor").
- **Several files.** One `main.pg`. No imports of the visitor's own modules, no assets (textures, fonts
  beyond the engine's), no `project.sz`.
- **Saving the visitor's code on a server, sharing links.** Not asked. (The editor may keep the last text
  in the browser's storage for convenience. That is the builder's call.)
- **Keeping one engine alive between runs.** Turned down (see Approaches).
- **Live articles' code boxes** (the Writer's project 6). Related, and they may reuse this later, but not
  part of this work.

## Anti-goals

- **A failure the visitor cannot see.** A script that does not compile, crashes, or loops forever must
  never leave a silent black canvas. An error says what and where in the log. A Run while a program runs
  stops it (in a browser that cannot isolate a frozen frame, the page has said ahead of time that a
  reload is needed; see goal 6).
- **Leftovers from the last run** behaving as if they were part of this one.
- **A page that needs a rebuild per script.** The page is built once. Scripts are compiled in the browser.
- **Tools in Python** (the self-hosting rule). Any build helper is PgScript, CMake or the page's own JS.

## Constraints and what exists

- The web runner (`/examples/Columba/webmain.cpp`, `/examples/Columba/application.cpp`) already links the
  compiler. `ColumbaApp` runs each script with `programVm->interpretFromFile(script)`, unless only the
  `.pgc` is there. So a source file written into the wasm's in-memory file system at `/program/main.pg`
  compiles and runs as on the desktop.
- `pg::WebProgram` (`/examples/Columba/webprogram.h`) carries the level (`O0` here), the size and the save
  name. Today it is written per export by `columba --export-web` as `program.cpp`. The playground has one
  fixed `WebProgram`.
- `print` writes to `std::cout` (`/src/Engine/ECS/entitysystem.cpp`, around line 936). On the web, that is
  `Module.print`.
- Readable bytecode: `disassembleChunk` (`/src/Engine/Compiler/compiler_debug.h`), as
  `PgCompilerBootstrap --dump-bytecode` prints it. `interpretFromFile`'s `dumpByteCode` argument writes the
  binary `.pgc`, not text, so it is not the one to use.
- The exported page template is `/examples/Columba/web/index.html.in`, with `Module.print`/`printErr`,
  the loading status and the abort handling. The playground's runner frame can start from it.
- Web builds live in `/em-nothreads` (the user builds; give `make <target>` without `-j`). The site is
  `/home/corse/Documents/AstroTest`, with demos as folders in `/public/demos/<slug>/`, listed by
  `/src/pages/demos/index.astro` (with `cover.png` and an optional `metadata.json`).
- Saves: an exported page saves in IDBFS under `/save/<saveName>/`. A playground run must not read a save
  from an earlier run (goal 2).

## Approaches

**A. A fresh runner for every Run (chosen by the author).** The playground page holds the editor, the log
and the bytecode panel. The runner is in an `<iframe>`. Run hands the editor's text to a new runner frame.
The frame writes it to `/program/main.pg` before `main` runs, and the engine starts as an exported page
does. `print`, errors and the bytecode text go back to the outer page (for example, with `postMessage`).
A new Run throws the old frame away. This gives a clean state for free and reuses the start-up path that
already works. It costs an engine start per Run. The wasm is cached, so this is expected to be about a
second. Measure it early.

**B. One engine kept alive, the program restarted inside it.** Instant reruns, but the engine cannot
forget a program cleanly today (the same reason hot reload is parked). It is a much bigger job, and
leftover state would confuse a first-time visitor. Turned down.

**C. A separate calculation-only VM plus the engine for drawing.** Two runtimes that behave differently,
and a script that both prints and draws gets confusing. Dropped.

## Decided

- Layout: editor left, canvas right, log bottom right. Bytecode panel tucked away, log mainly visible.
- O0, interpreted, sandboxed in the visitor's browser.
- A fresh runner for every Run (approach A).
- For first-time users. The starters are a calculation and a square on the canvas.
- Endless loops: a sandboxed runner frame (goal 6).
- Handler errors stop the program (goal 7).
- Its own Astro page, `/playground`, with the site's layout and a nav link. The runner frame's build
  output goes under `/AstroTest/public/playground/`. Not a folder in `/demos/`, so it does not open in the
  demos modal.

## My calls (not confirmed by the author)

- "Visual" means a Columba program on the canvas. A script that draws nothing still runs, and its output
  shows in the log only.
- The no-threads build, so the page works anywhere and in an article frame.
- A sample picker with the two starters, opening on the square.
- Plain `<textarea>` editor with a line-number gutter, no library.
- **Start time per Run.** Measured as the first step after the frame runs at all. Up to about 3 seconds
  on a warm cache is acceptable. Past that, the plan gets a task to cut it (a smaller `/engine` pack, the
  compiled `WebAssembly.Module` handed from the page to each new frame), before approach B is reconsidered
  with the author.
- **Error wording.** The engine's messages stay as they are (desktop output and tests match them). The
  page's JS reshapes and filters them: it keeps the script's errors ("Syntax Error: ... at line 3, column
  5, in file: /program/main.pg." becomes "line 3: ..."), and drops engine plumbing lines such as
  "StandardSystemImpl: Check VM error messages above for details". The playground build turns on only
  the error lines it needs, not every engine log. This ties the page to today's wording. A test in the
  playground's own checks catches a change.

## Left to the builder

- **How the source reaches the frame.** URL hash, `postMessage` before start, `sessionStorage`, or
  `Module.preRun` writing to `FS`. Whichever is reliable on a fresh frame.
- **How errors reach the log.** For example: a build define for the playground target that turns
  `LOG_ERROR` on under `__EMSCRIPTEN__`, or a logger sink that writes errors to `std::cerr`. Either way,
  compile errors (parser `errorAt`) and runtime errors (`VM::runtimeError` plus where it stopped) must
  arrive as lines the page can show, with the line number.
- **How the bytecode text is made.** Disassemble each compiled function after compile (as
  `--dump-bytecode` does at O0) and write it to a file or to the page. Only when the bytecode panel will
  show it, if that is cheaper.
- **The CMake target.** A fixed web build (for example, `ColumbaPlayground`) with its own main and the one
  `WebProgram`, built in `/em-nothreads`, plus the step that copies it to `/AstroTest/public/playground/`.
- **How the page tells a browser that isolates the frame from one that does not**, for goal 6's note.
  For example, feature-detect, or check whether the page still responds after Run.
- **Saves.** No save folder for the playground's `WebProgram`. The sandboxed frame has no IndexedDB, so
  nothing is mounted for saves.
- **Canvas size.** It follows the right-hand panel, as the exported page follows its frame.
- **Samples' exact text.** Short, commented for a first-time reader, in the site's simple voice.
