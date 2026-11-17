# Writer home screen and ideas tab Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The Writer opens on a home screen (Articles and Ideas tabs); ideas are sorted (accept, decline, restore), the author writes their own with notes, and the tool gains the commands behind it.

**Architecture:** The `article` tool (PgScript, `/tools/writer/`) owns `ideas.json` and gains `accept`, `restore`, `notes`, notes on `idea`, the `accepted` status and three numbers per article in `articles --json`. The Writer's model (`/examples/Writer/model/`, tested by `test_writer`) parses them and decides the groups, buttons and row texts; the window (`/examples/Writer/ui/`) keeps one `WriterSystem` class but its member definitions split into a file per screen.

**Tech Stack:** PgScript (tool + its tests with the fake claude), C++17, ColumbaEngine ECS UI, GoogleTest.

**Spec:** `/docs/superpowers/specs/2026-11-17-writer-home-and-ideas-design.md`

## Global Constraints

- Work on branch `Chronicle` in `/home/corse/Documents/PgEngine`; build in `/release` with `make -j4 <target>`; never a bare `-j`.
- Commit, never push. Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Tooling stays PgScript; never Python in the repo.
- Parallel sessions share the tree: no `git stash`, no whole-file rewrites of files others may touch; stage only this plan's files.
- Never run the real `claude`; tool tests use `tools/writer/test/fake-claude.sh`. Window checks run on the scratch copy of the site (`$ARTICLE_SITE` = `/tmp/claude-1000/-home-corse-Documents-PgEngine/ead7fc2c-4ca2-45e0-b4ff-c5cad2b0088d/scratchpad/site`), never the author's `/home/corse/Documents/AstroTest/writer/`.
- The author may have their own Writer open: never `pkill` it; screenshot only my process's window (`scratchpad/myshot.sh <name> <pid>`).
- Run the Writer from the repo root (`release/Writer`), with `timeout -s KILL` and a `WRITER_SCRIPT` ending in `quit`.
- Statuses, in order: `new` (shown "To sort"), `accepted`, `planned`, `written`, `declined`.
- An idea of the author's is made `accepted`. Find new ideas adds; nothing is thrown away. No deleting ideas.

## Review Focus

1. Notes with line breaks, quotes, `--` at the start or non-ASCII (é): reach `ideas.json` intact through argv and come back in the panel unchanged.
2. A `notes` save or Accept clicked while a command runs: refused with a log line, the typed notes stay in the box (not lost).
3. Old `ideas.json` / `record.json` without `notes`, `accepted` or the new article numbers: everything still parses (empty notes, counts 0).
4. Clicking another idea or switching tab with unsaved notes: they are saved first when idle; when a command runs the panel stays on the idea and says why.
5. The home list with no article and no idea (a fresh site): both tabs show a one-line hint, nothing crashes.

---

### Task 1: The tool: accepted, accept, restore, notes

**Files:**
- Modify: `/tools/writer/lib/ideas.pg` (statuses, `commandIdea`, new `commandAccept`, `commandRestore`, `commandNotes`), `/tools/writer/article.pg` (dispatch + usage), `/tools/writer/lib/steps_plan.pg` (plan accepts `accepted`; notes to the prompt), `/tools/writer/prompts/plan.md`, `/tools/writer/README.md`
- Test: `/tools/writer/test/t_ideas.pg`, `/tools/writer/test/t_plan.pg`

**Interfaces:**
- Produces (CLI): `article accept <id>`, `article restore <id>`, `article idea "<title>" ["notes"]`, `article notes <id> "<text>"`; idea field `notes` (string, "" by default); `IDEA_STATUSES = ["new", "accepted", "planned", "written", "declined"]`.

- [ ] **Step 1: Write the failing tests** in `t_ideas.pg` (after the existing `idea "My own"` block; adjust that block's expectations: status `accepted`, notes `""`):

```
var noted = runTool(site, ["idea", "Inline caches", "Line one\n\"quoted\" é\n--not an option"], "")
checkEq("idea with notes exits 0", noted.code, 0)
var nIdea = lastIdeaOf(readJson(site + "/writer/ideas.json"))   // the highest id
checkEq("own idea accepted", nIdea.status, "accepted")
checkEq("notes kept intact", nIdea.notes, "Line one\n\"quoted\" é\n--not an option")
checkEq("notes replaced", runTool(site, ["notes", toString(nIdea.id), "New notes"], "").code, 0)
checkEq("notes now", findIdea(readJson(site + "/writer/ideas.json"), nIdea.id).notes, "New notes")
checkEq("accept a new idea", runTool(site, ["accept", "3"], "").code, 0)
checkEq("accepted", findIdea(readJson(site + "/writer/ideas.json"), 3).status, "accepted")
checkEq("accept twice fails", runTool(site, ["accept", "3"], "").code, 1)
checkEq("restore a new idea fails", runTool(site, ["restore", "4"], "").code, 1)
// after the existing decline of 2:
checkEq("restore declined", runTool(site, ["restore", "2"], "").code, 0)
checkEq("restored to new", findIdea(readJson(site + "/writer/ideas.json"), 2).status, "new")
checkEq("accept 99 fails", runTool(site, ["accept", "99"], "").code, 1)
check("list shows accepted", contains(runTool(site, ["ideas", "list"], "").out, "accepted"))
```

In `t_plan.pg`: an `accepted` idea with notes plans (exit 0, status `planned`), and the logged prompt contains `the author's notes: <the notes>`; an idea without notes gives `the author's notes: (none)`. `notes` on a planned idea exits 1.

- [ ] **Step 2: Run** `release/PgCompilerBootstrap tools/writer/test/run.pg ideas` and `… run.pg plan`. Expected: the new checks FAIL (unknown commands, status `new`).

- [ ] **Step 3: Implement.** `commandAccept(config, idText)` (`new` only), `commandRestore(config, idText)` (`declined` only), `commandNotes(config, idText, text)` (refused for `planned`/`written`), `commandIdea(config, title, notes)`; each fails with a message naming the idea's status when refused; dispatch `idea` with 1 or 2 args. `commandPlan` accepts `new`, `accepted`, `planned`; values gain `ideaNotes` (the notes, or `(none)`), `prompts/plan.md` gets `- the author's notes: {{ideaNotes}}` under "why it is worth reading". Usage text and README list the new commands.

- [ ] **Step 4: Run** the whole tool suite `release/PgCompilerBootstrap tools/writer/test/run.pg`. Expected: `… passed, 0 failed`.

- [ ] **Step 5: Commit** "article: accepted ideas, accept/restore, the author's notes".

### Task 2: The tool: article numbers in `articles --json`

**Files:**
- Modify: `/tools/writer/lib/state.pg` (`commandArticles`)
- Test: `/tools/writer/test/t_state.pg`

**Interfaces:**
- Produces: each entry of `articles --json` gains `chapters` (int, the plan's chapters), `kept` (int, chapters whose kept file is non-empty), `published` (bool). A broken plan: `chapters: 0, kept: 0`, `published` from the record.

- [ ] **Step 1: Failing tests** in the `articles --json` block of `t_state.pg`: `checkEq("its chapters", only.chapters, <the planned site's chapter count>)`, `checkEq("none kept", only.kept, 0)`, `checkEq("not published", only.published, false)`; then write a non-empty `chapters/01.md` and an empty `chapters/02.md` and check `kept == 1`; the broken-plan entry has `chapters == 0`.
- [ ] **Step 2: Run** `… run.pg state`. Expected: FAIL (fields none).
- [ ] **Step 3: Implement** from `articleState`'s chapters (kept = `files.kept` and the file's trimmed text non-empty) and the record's `published`.
- [ ] **Step 4: Run** the whole tool suite. Expected: 0 failed.
- [ ] **Step 5: Commit** "article: chapters, kept and published in articles --json".

### Task 3: The Writer's model: the new fields, the groups, the buttons, the rows

**Files:**
- Modify: `/examples/Writer/model/state.h`, `/examples/Writer/model/state.cpp`
- Create: `/examples/Writer/model/home.h`, `/examples/Writer/model/home.cpp`
- Modify: `/CMakeLists.txt` (home.cpp in `Writer` and `test_writer`; `test/writer/home.cc` in `test_writer`)
- Test: `/test/writer/home.cc`, `/test/writer/state.cc`

**Interfaces:**
- Produces:
  - `Idea` gains `std::string notes; std::vector<std::string> sources;`; `ArticleEntry` gains `int chapters = 0, kept = 0; bool published = false;` (absent fields keep the defaults).
  - `struct IdeaAction { std::string label; std::vector<std::string> args; std::string opens; };` (`opens`: a slug to open instead of a command, else "").
  - `std::vector<IdeaAction> ideaActions(const Idea& idea);`
    `new` → Accept `{"accept", id}`, Decline `{"decline", id}`; `accepted` → Plan `{"plan", id}`, Decline; `planned` → Open (opens slug), Plan again `{"plan", id, "--again"}`; `written` → Open; `declined` → Restore `{"restore", id}`. A planned/written idea with no slug has no Open.
  - `struct IdeaGroup { std::string status, heading; std::vector<Idea> ideas; };`
    `std::vector<IdeaGroup> ideaGroups(const std::vector<Idea>& ideas);` five groups always, in status order, headings "To sort", "Accepted", "Planned", "Written", "Declined"; an unknown status goes to "To sort".
  - `std::string articleRowText(const ArticleEntry& a);` e.g. `"3/6 kept · next: draft chapter 4"`, with ` · published` appended when published; `"no chapters · next: …"` when chapters is 0.
  - `bool notesEditable(const Idea& idea);` true for `new` and `accepted`.

- [ ] **Step 1: Failing tests** `WriterHome.IdeaActionsPerStatus` (each status above, exact labels and args with the id as a string), `WriterHome.GroupsInOrder` (five headings in order, an idea with status "odd" lands in To sort), `WriterHome.ArticleRowText` (`{chapters 6, kept 3, next.label "draft chapter 4"}` → `"3/6 kept · next: draft chapter 4"`; published adds `" · published"`; chapters 0 → `"no chapters · next: …"`), `WriterHome.NotesEditable`; `WriterState.IdeaNotesAndSources` and `WriterState.ArticleNumbers` (present and absent).
- [ ] **Step 2: Run** `make -j4 test_writer` in `/release`. Expected: compile errors (names missing).
- [ ] **Step 3: Implement** in `home.cpp` and `state.cpp`.
- [ ] **Step 4: Run** `release/test_writer`. Expected: all pass.
- [ ] **Step 5: Commit** "Writer model: idea groups and actions, article rows".

### Task 4: The window split into a file per screen (no change in behaviour)

**Files:**
- Modify: `/examples/Writer/ui/writerview.cpp` (keeps: init, frame, shutdown, commands, input, shared drawing — `button`, `link`, `placeField`, `fieldText`, `layout`, `layoutTop`, `layoutLog` — the log)
- Create: `/examples/Writer/ui/articleview.cpp` (articles and files, save/disk, strip, files panel, editor, preview), `/examples/Writer/ui/ideasview.cpp` (loadIdeas, scan, addIdea, layoutIdeas, menu)
- Modify: `/CMakeLists.txt` (the two new sources in `Writer`)

**Interfaces:** `WriterSystem` in `writerview.h` unchanged; member definitions move verbatim.

- [ ] **Step 1: Move** the definitions; shared colours and helpers (`inside`, colour constants, `countMarkers`) go to a new `/examples/Writer/ui/common.h` included by the three files.
- [ ] **Step 2: Build** `make -j4 Writer`. Expected: builds, no warnings from the moved code.
- [ ] **Step 3: Smoke** `WRITER_SCRIPT="3 click 47 123; 4 type ZQXSPLIT; 5 key ctrl+s; 6 quit"` on the scratch site: plan.md of the open article contains `ZQXSPLIT` (then restore it from `scratchpad/plan.bak`).
- [ ] **Step 4: Commit** "Writer: the window's screens in a file each".

### Task 5: The home screen and its Articles tab

**Files:**
- Modify: `/examples/Writer/ui/writerview.h` (`Mode { Home, Article }`, `enum class Tab { Articles, Ideas }`, `Tab tab`), `/examples/Writer/ui/writerview.cpp` (start on Home; `layoutTop` per mode), `/examples/Writer/ui/articleview.cpp` (no title menu; Home button)
- Create: `/examples/Writer/ui/homeview.cpp` (`layoutHome(float y0, float y1)`, `layoutArticles(float y0, float y1)`)
- Modify: `/CMakeLists.txt`

**Interfaces:**
- Consumes: `articleRowText`, `ArticleEntry` (Task 3).
- Produces: `void showHome(Tab tab)` (saves the open file first; refuses when the save is refused), `void openArticle(const std::string&)` switches to `Mode::Article`.

- [ ] **Step 1: Implement.** Home top bar: the app's name "Writer" on the left, tabs "Articles" / "Ideas" (the active one highlighted). Articles tab: a scrollable list, one row per article (title in `ui-bold`, `articleRowText` under it in the small scale); a click opens it; with no article, the hint "No article yet: accept an idea and Plan it in Ideas." Article top bar: a "Home" button left of the title, Preview on the right; the title no longer opens a menu; `layoutMenu` and `menuOpen` go. The strip is drawn only in Article mode. The editor is hidden on Home, shown in Article (as `showMode` does today). The app starts on Home, Articles tab; `loadArticles` no longer opens an article.
- [ ] **Step 2: Build and check by script** on the scratch site: start → screenshot shows both articles with their row text; `click` on the second row → its title in the top bar; `click` Home → back on the list. Expected as described, read from the screenshots.
- [ ] **Step 3: Run** `release/test_writer` and `release/t1` (from `/release`). Expected: all pass.
- [ ] **Step 4: Commit** "Writer: a home screen with the articles".

### Task 6: The Ideas tab: groups, my idea, the reading panel

**Files:**
- Modify: `/examples/Writer/ui/ideasview.cpp`, `/examples/Writer/ui/writerview.h`, `/examples/Writer/ui/writerview.cpp` (focus set, submitted, mouse wheel per tab)

**Interfaces:**
- Consumes: `ideaGroups`, `ideaActions`, `notesEditable`, `Idea.notes/sources` (Task 3); the CLI of Task 1.
- Produces: members `int readingId = 0;` (0: no panel), `_unique_id titleField, notesField, readNotesField;` `bool readNotesDirty;` `void readIdea(int id);` `void saveReadNotes();`.

- [ ] **Step 1: Implement.**
  - Top of the tab: Find new ideas (`ideas` with the Days/Direction fields, as `scan(false)`), Scan again (`scan(true)`), Days, Direction.
  - Left column (the list): the five groups from `ideaGroups`, a heading "To sort (11)" each, an empty group shows its heading only; each row: title, theme in the small scale, and the buttons from `ideaActions` (an `opens` button opens that article). A click on the row (outside its buttons) calls `readIdea(id)`; the read row is highlighted.
  - Right column (about 40% of the width): with no idea read, "My idea": Title (single line `titleField`), Notes (multi-line `notesField`), "Save idea" → `{"idea", title, notes}` (notes omitted when blank; refused with a log line when the title is blank); on success both fields are emptied. With an idea read: its title, question, why, theme, sources (one per line), then Notes: `readNotesField`, editable only when `notesEditable`; "Save notes" → `{"notes", id, text}`; "Close" back to My idea.
  - Unsaved read notes (`readNotesDirty`): `readIdea` of another id, Close and switching tab or mode save them first when idle; when a command runs they stay and the log says "notes not saved yet: a command is running"; no switch happens.
  - All commands go through `requestRun`; a request while a command runs is no longer silent: the log says "wait: <running command> is running" and the fields keep their text. After each, ideas and articles are read again and the read idea refreshed (its notes field set only when not dirty).
  - With no idea at all: "No ideas yet: Find new ideas, or write your own on the right."
- [ ] **Step 2: Build and check by script** on the scratch site: Ideas tab screenshot shows the groups; Accept on the first To sort idea moves it to Accepted (read `ideas.json`); type a title and a two-line note (`type`, `key enter` in the notes box), Save idea → `ideas.json` has it `accepted` with the notes; click it, edit notes, Save notes → updated; Decline then Restore → back to `new`. Expected: each change found in the scratch `ideas.json`.
- [ ] **Step 3: Run** `release/test_writer`, `release/t1` (from `/release`), the tool suite. Expected: all pass.
- [ ] **Step 4: Commit** "Writer: the Ideas tab — sort, my idea, read and edit notes".
