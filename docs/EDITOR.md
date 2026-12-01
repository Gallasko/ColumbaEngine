# The editor

`ColumbaEngineEditor` makes scenes for programs `columba` runs, with no C++. Run it from the repo root (it reads its own
`res/` from there):

```
./release/ColumbaEngineEditor                 # the start screen
./release/ColumbaEngineEditor path/to/project # that project
```

Design: `/docs/superpowers/specs/2026-11-20-editor-design.md`. This page covers phase 1: projects, the scene view and
assets. Components, prefabs, systems and Play come in phase 2; extensions in phase 3.

## Projects

The start screen has **New project...** (an empty folder, then a name), **Open folder...** and the recent projects.
A new project is the Empty template: `project.sz`, an empty `scenes/main.sz`, and empty `assets/` and `systems/`.
The project's format is in `/examples/Columba/README.md` ("Projects").

One project per run: opening another one, from the top bar's **Open**, saves or asks, then restarts the editor on it.
The title bar shows `<project> - <scene>`, with `*` while the scene has changes not saved.

Recent projects and the grid settings are kept in `~/.config/columba/editor.sz` (`$XDG_CONFIG_HOME` if set).

## The scene view

- The blue outline is the game's window (the project's size): what `columba` shows.
- Wheel: zoom at the mouse (0.25 to 8). Middle-drag: pan. Home: back to the game frame at zoom 1.
- Right-click: add a Sprite, a Shape or a Text where you clicked.
- Click to select, drag to move; the outline's handles resize and rotate.
- Moves and resizes land on the grid. Hold Alt to place freely. **Grid** (top bar) turns snapping on and off,
  **Step** sets the grid's step.

## Editing

Every edit can be undone: moves, resizes, rotations, a field typed in the inspector, an entity added, duplicated or
deleted, a component added, an asset imported.

| Key | |
|---|---|
| Ctrl+Z | undo |
| Ctrl+Y | redo |
| Ctrl+D | duplicate the selection, one grid step down and right |
| Delete | delete the selection |
| Ctrl+S | save the scene (top bar: **Save**) |

## Assets

**Import** (top bar) copies images (`.png`) and fonts (`.ttf`, `.otf`) into `assets/` and adds them to the project. A
`.png` with a `.json` of the same name beside it is an atlas. A name already taken gets `_2`, `_3`...

The assets show along the bottom of the scene view. Drag an image onto the scene to place a sprite of the image's size.
A text names its font by the asset's name; the runner's own font is `default`.

## Not yet

- Closing the window with changes not saved does not ask: save first.
- Scene entities moved under a side panel draw over it.
- Renaming an asset, texture and font pickers in the inspector, script components in the inspector: phase 2.
