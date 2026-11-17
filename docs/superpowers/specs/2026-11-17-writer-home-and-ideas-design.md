# Writer: a home screen and the ideas tab — design

Approved by the author 2026-11-17. Builds on the Writer app (`/examples/Writer/`, design
`2026-11-16-writer-app-design.md`) and the `article` tool (`/tools/writer/`).

## Why

The author wants to see at a glance every article in progress, and to keep track of article ideas:
sort the ones Claude finds (accept or reject), ask for more, and write down their own. Today the app
opens straight into one article, the others sit in a menu under the title, and the Ideas screen
hides behind a button with only Plan and Decline; an idea of the author's own is a bare title.

## Goals

- The app opens on a **home screen** with two tabs, **Articles** and **Ideas**.
- **Articles tab:** one row per article: title, chapters kept out of the plan's (`3/6 kept`), the
  next step, published or not. A click opens the article screen as it is today.
- The article screen gets a **Home** button in its top bar; it replaces the menu under the title
  (the menu's "A new plan beside this one" moves to the article's own idea: see below).
- **Ideas tab**, grouped by status, each with its own buttons:
  - **To sort** (status `new`): Accept, Decline.
  - **Accepted** (new status `accepted`): Plan, Decline.
  - **Planned**: Open (the article), Plan again (the old menu entry "A new plan beside this one").
  - **Written**: Open.
  - **Declined**: Restore (back to To sort).
  - On top: **Find new ideas** (today's Scan), Scan again, Days, Direction: unchanged in behaviour,
    new ideas are added and nothing is thrown away.
- **My idea:** a Title line and a multi-line Notes box, and Save idea. An idea of the author's goes
  straight to **Accepted**. Its notes go to Claude when it is planned.
- **Click an idea to read it:** a panel shows its question, why, theme, sources and notes. The
  notes of an idea not yet planned can be edited there (saved like a file: autosave and Save).

## Non-goals

- No change to how ideas are found (the scan, its prompt).
- No priorities, tags, or reordering inside a group.
- No deleting ideas: Decline is the bin, Restore undoes it.

## The tool (`/tools/writer/`)

- New status `accepted` in `IDEA_STATUSES`, between `new` and `planned`; `ideas list` shows it.
- `article accept <id>`: `new` → `accepted`. Any other status fails with a message.
- `article restore <id>`: `declined` → `new`. Any other status fails.
- `article idea "<title>" ["notes"]`: the idea is made `accepted` (no longer `new`), with `notes`.
- `article notes <id> "<text>"`: replaces an idea's notes; refused once it is `planned` or `written`.
- `plan` gives the notes to Claude: a line `- the author's notes: …` in `prompts/plan.md`
  (`(none)` when empty). `plan` keeps working on `new` ideas from the command line.
- `articles --json` adds per article `chapters` (in the plan), `kept` (chapters with a non-empty
  kept file) and `published` (bool).
- Every change tested in `tools/writer/test/` with the fake claude, as the rest.

## The Writer (`/examples/Writer/`)

- `Mode` becomes Home (tab Articles or Ideas) and Article. The app starts on Home, Articles tab.
- The screens move out of `ui/writerview.cpp` (≈1,200 lines) into a file each: the home
  (articles list), the ideas tab, the article screen; the shared pieces (painter, buttons, fields,
  hits, the command runner, the log) stay in one place. The log stays at the bottom of every screen,
  so a command's lines show wherever the author is.
- What the screens decide that can be tested without a window goes in `model/` with tests in
  `test/writer/` (the groups and their buttons per status, the article row's text).
- Commands run as today, one at a time; buttons are off while one runs. After any command the
  articles and ideas are read again.
- The notes box is a multi-line `TextEditorComponent`; the title a single-line one.

## Calls left to the builder

- Exact sizes, colours and the reading panel's place (right of the list or under the clicked row).
- Whether the reading panel's notes save on autosave only or also on leaving the panel.
