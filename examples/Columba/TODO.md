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

## Phase 4

- The web build and the export command (spec section 6), when the author says go.
