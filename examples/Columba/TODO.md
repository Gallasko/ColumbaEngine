# columba: to do

## Later: hot reload that keeps the state (phase 3b)

Parked on 2026-11-30, for later. Plan: `/docs/superpowers/plans/2026-11-30-columba-runner-3b-hot-reload.md`.

- Done: the AST transform that keeps a program's system declarations (`keepSystemDeclarations`, 209312d5).
- Started, not built: a script system declared by a `ScriptSystemSpec`, and `StandardSystemImpl::rewire` to give a live system new hooks while keeping its `sysData`. The work in progress is saved, uncommitted, in `.superpowers/sdd/2026-11-30-columba-runner-3b-hot-reload/` (`task2-wip.patch`, `scriptdeclarations.h`, `scriptprogram.cc`). That folder is git-ignored, so `git clean -fdx` deletes it.
- Still to do: the registry forgets function hooks; `ScriptProgram` (reload `main.pg`: systems kept, added and removed by name, all or nothing); F5 restart; the folder watch; the runner's `[columba]` lines; README.
- Until then, hook files still reload on their own (`ScriptRegistry`). A change to `main.pg`, or to a file declaring function handlers, needs a restart.

## Small things left from the program API (phase 3a)

- Two overlapping Buttons at the same z (100) both fire on one click.
- `ui.find` uses the cached entity pointer; a deleted named child could give a stale entity.
- A Button's internal names (`bg`, `label`) can be found by `find`; changing a button's text is not documented.
- `loadFont` of a bad file under a name already loaded passes silently.
- `window.setSize` keeps the asked size even when SDL refuses it (maximised, fullscreen).
- Tests to add: a 3-value vector proxy, float vectors, a bad colour leaving the field unchanged, a button over a button.

## Small things left from the samples (phase 3c)

- A texture or atlas loaded from an `onEvent` handler is uploaded at once on an ECS worker thread: `canUploadNow()` only asks whether the ECS runs, and it is marked not running while event handlers run. GL calls belong to the main thread. Older than 3c, and `loadTexture` has it too.
- `atlasMap` is written by the render pass (a queued atlas) while ECS threads read it to build draw calls: a data race for an atlas loaded from a hook (`loadAtlasTexture`, `loadGridAtlas`).
- `queueRegisterGridAtlas` captures with `[=, this]` (C++20 syntax in a C++17 project) and has no guard of its own for a frame size of 0.
- `loadGridAtlas`: the frame-size error does not name the file; a name holding a `.` is accepted, but its frames can never be shown (`Texture2D` splits on the `.`); a file with a good header and a broken body passes.
- A runner option written after `main.pg` goes to the program without a word (`columba main.pg --quit-after 3` never quits). A note on stderr when a program argument looks like a runner option would help.
- The atlas sample: a frame width given without a height is ignored; an absolute path is found by its leading `/` only (not `C:\`); a huge sheet stops halving at 0.1875; any mouse button picks a frame.
- The boids' neighbour grid does not wrap, so a flock loses its neighbours across an edge for a moment.
- A `const` made from `args` breaks in a handler (handlers see consts, not `args`): worth a line in the README.
- Tests to add: a non-image file given to `imageSize`; `args` and `launchFolder` reaching `main.pg` (checked by hand).

## Phase 4

- Built 2026-12-08: `columba --export-web` (/docs/superpowers/specs/2026-12-08-columba-web-export-design.md), see the README's Web section.
- Built 2026-12-08: `columba --export` (/docs/superpowers/specs/2026-12-08-columba-desktop-export-design.md), see the README's Desktop section. Next for it: a Windows tree's export when wanted.
- Next: one save storage for both web builds (OPFS with threads, IndexedDB without; a save made while a page without threads closes may be lost).
