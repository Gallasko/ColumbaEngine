# Writer console, proposals and history Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** An always-visible outline and a console on the article screen where the author talks with
Claude, gets proposals (accept/reject) on the plan and chapters, and a per-article history of every
change by the author, Claude or the tool.

**Architecture:** The `article` tool (PgScript) owns everything: the history (`history.jsonl`,
snapshots, line diff), the console turn (`ask`), proposals (`apply`, `reject`), `edited`, `fits`,
`converse`, `conversation`. The app (C++) calls them as it calls every other step, and shows the
outline, the conversation and the proposal card.

**Tech Stack:** PgScript (`release/PgCompilerBootstrap`), the tool's test harness with
`fake-claude.sh`; C++ ColumbaEngine UI, GoogleTest (`test_writer`, `t1`).

**Spec:** `/docs/superpowers/specs/2026-11-17-writer-console-and-history-design.md`

## Global Constraints

- Work on branch `Chronicle` in `/home/corse/Documents/PgEngine`; build in `/release` with
  `make -j4 <target>`, never a bare `-j`. Stage only this plan's files; never commit
  `scripts/generate_pass_docs.py`. No `git stash`. Commit, never push.
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Tool tests: `release/PgCompilerBootstrap tools/writer/test/run.pg [group]` (fake claude only;
  never the real `claude`).
- App checks by script only on the scratch site
  `/tmp/claude-1000/-home-corse-Documents-PgEngine/ead7fc2c-4ca2-45e0-b4ff-c5cad2b0088d/scratchpad/site`,
  with `timeout -s KILL` and the script `quit` step; never `pkill` Writer; never touch AstroTest.
- "Claude reads and answers, the tool writes every file": the app never writes `history.jsonl`,
  snapshots or `proposal.json`.
- Painter z values are whole numbers.
- History events: one JSON object a line, appended, never rewritten. `by` is `author`, `claude` or
  `tool`.
- Changeable by a proposal: `plan.md` and existing `chapters/NN.md` (two digits, no voice). Tracked
  by the history: `plan.md`, `plan-new.md`, `chapters/NN.md`, `code/NN.md`; writer-wide
  `guide.md`, `voices.md`, `questions.md` under slug `-` (`<writer>/history.jsonl`).
- The console replays at most the last 12 turns since the last `conversation-new` event.
- Selection positions on the command line: `L:C`, L the 1-based line, C the 0-based **byte** column
  (PgScript `strlen`/`substring`/`indexOf` count bytes, as `TextPos::column` does).
- PgScript cannot delete a file: "no pending proposal" is `proposal.json` missing or holding `null`.

## Review Focus

1. The author edits the file between Ask and Accept (lines added above the selection, or the
   selected text itself changed): Accept applies at the moved place, or fails with the reason and
   writes nothing; never a half-applied proposal. (Test: Task 3, `apply after the author's edit`.)
2. A selection after non-ASCII text (`é`, `«`) on the same line: the selected text the tool reads
   is exactly what the author selected. (Test: Task 3 `selection after é`; Task 4 `AskArgsByteColumns`.)
3. Claude answers with a `before` found twice or not at all, a draft file, or a path out of the
   article (`../record.json`): that change is dropped with its reason, the rest stands.
   (Test: Task 3 `dropped changes`.)
4. An article made before this feature: the first command or open writes `baseline` events, never
   an author `edit` of the whole file. (Test: Task 1 `baseline first`, Task 2 `old article`.)
5. Unsaved editor text when Accept or Send is pressed: it is saved and recorded as the author's
   edit before the accepted change, and the reloaded file holds both. (Test: Task 6 script `accept
   with unsaved text`.)

---

### Task 1: The history core (`appendFile`, line diff, snapshots, `edited`)

**Files:**
- Modify: `/src/Engine/Files/filemodule.h` (native `appendFile`)
- Create: `/tools/writer/lib/history.pg`
- Modify: `/tools/writer/article.pg` (import, dispatch `edited`, usage), `/tools/writer/README.md`
- Create: `/tools/writer/test/t_history.pg`; Modify: `/tools/writer/test/run.pg` (imports)

**Interfaces:**
- Produces (PgScript, `lib/history.pg`):
  - `appendFile(path, text)` (native, file module): appends, creates the file when missing.
  - `historyRoot(config, slug) -> string`: `config.writer` when slug is `"-"`, else `articleDir`.
  - `lineDiff(before, after) -> [{at, before, after}]`: lines split on `"\n"` (a final newline is an
    empty last line), LCS; `at` the 1-based line in `before` where the hunk starts (an insertion:
    the line it goes before); `before`/`after` the hunk's lines joined with `"\n"`.
  - `appendEvent(config, slug, event) -> event`: sets `time` (`nowMs()`) and `id`
    (`"<time>-<counter>"`, the counter per process), appends `json.stringify(event)` + `"\n"`,
    and for every file the event names (`event.file`, each `hunks[i].file`) sets
    `.history/last.json[file] = {kind, proposal}`.
  - `readEvents(config, slug) -> [event]`.
  - `snapshotPath(config, slug, rel)`: `<root>/.history/<rel with "/" as "__">`.
  - `trackedFiles(config, slug) -> [rel]`: the existing tracked files (Global Constraints).
  - `isTracked(slug, rel) -> bool`: the name pattern only.
  - `noteFile(config, slug, rel, by, outside) -> event | none`: missing file: none. No snapshot:
    `{kind:"baseline", by:"tool", file, text}`. Differs: `{kind:"edit", by, file, outside,
    follows, hunks}` (`hunks[i].file = rel`; `follows` = the proposal id when `last.json[rel].kind
    == "accepted"`, else none). Snapshot updated. Same: none.
  - `noteOutside(config, slug)`: `noteFile(…, "author", true)` on every tracked file.
  - `recordStep(config, slug, kind, by, fields, rels) -> event`: hunks of each rel against its
    snapshot (no snapshot: `""`), snapshots updated, event `fields + {kind, by, hunks}` appended.
  - `commandEdited(config, slug, rel, outside)`: refuses an untracked rel ("not a tracked file");
    prints `recorded <kind>` or `no change`.
- CLI: `article edited <slug|-> <file> [--outside]`.

- [ ] **Step 1: Write the failing tests** in `t_history.pg` (group `history`), on `plannedSite()`:
  - `lineDiff("a\nb\nc", "a\nB\nc")` → one hunk `{at:2, before:"b", after:"B"}`;
    `lineDiff("a\nc", "a\nb\nc")` → `{at:2, before:"", after:"b"}`; two separate changes → two hunks;
    equal texts → `[]`.
  - `baseline first`: `edited <slug> plan.md` on a fresh article → exit 0, `history.jsonl` has one
    line, `kind == "baseline"`, `text` == plan.md.
  - after changing one line of plan.md, `edited` again → an `edit` event, `by == "author"`, one hunk
    with that line, `outside == false`; `edited` again → `no change`, no new line.
  - `--outside` → `outside == true`.
  - an event text holding `"\n"` stays one line of `history.jsonl`.
  - `edited <slug> chapters/01-guide.md` → exit 1, "not a tracked file"; `edited - guide.md` writes
    `<writer>/history.jsonl`.
- [ ] **Step 2: Run** `release/PgCompilerBootstrap tools/writer/test/run.pg history` — Expected:
  FAIL (no `lineDiff`, unknown command `edited`).
- [ ] **Step 3: Implement** `appendFile` in `filemodule.h` (as `writeFile`, `std::ios::app`),
  rebuild `make -j4 PgCompilerBootstrap` in `/release`; then `lib/history.pg` and the dispatch.
- [ ] **Step 4: Run** the `history` group, then the whole suite — Expected: all pass (319 + new).
- [ ] **Step 5: Commit** `Writer tool: the history (events, line diff, snapshots, edited)`.

### Task 2: Steps recorded, plan changed since kept, `fits`

**Files:**
- Modify: `/tools/writer/lib/plan.pg` (`planSection`), `/tools/writer/lib/steps_plan.pg`,
  `/tools/writer/lib/steps_draft.pg`, `/tools/writer/lib/steps_publish.pg`,
  `/tools/writer/lib/state.pg`, `/tools/writer/article.pg`, README
- Test: `/tools/writer/test/t_history.pg` (group `steps`), `/tools/writer/test/t_state.pg`

**Interfaces:**
- Consumes: Task 1 `noteOutside`, `noteFile`, `recordStep`.
- Produces:
  - `planSection(text, n) -> string` (plan.pg): the raw lines from the line whose trim starts with
    `"## " + n + "."` up to the next line starting `"## "`, joined with `"\n"`, trailing
    whitespace trimmed; `""` when absent.
  - Record chapter entry field `planAtKeep` (string) set by `pick` and `mine`.
  - `state --json` chapters gain `planChanged` (bool): `planAtKeep` is a string and differs from
    the current `planSection`.
  - `article fits <slug> <n>`: fails "chapter n is not kept" unless kept; stores `planAtKeep`;
    `recordStep(…, "plan-fits", "author", {n}, [])`.
  - Events (each command calls `noteOutside` first, after opening the article):
    `plan` (`claude`, `{idea, model, again}`, the plan file it wrote), `code` (`claude`, `{n,
    model}`, `code/NN.md`), `draft` (`claude`, `{n, voices, instructions, again, model}`, no files),
    `pick` (`author`, `{n, voice}`, `chapters/NN.md`), `mine` (`noteFile` of `chapters/NN.md` by
    `author`, then `author`, `{n}`), `stitch` (`claude`, `{model, path}`), `share` (`claude`,
    `{model}`).

- [ ] **Step 1: Write the failing tests:**
  - `planSection` of a two-chapter plan for 1, 2 and 3 (`""`).
  - `steps`: after `draft` and `pick … 1 guide`: `history.jsonl` kinds in order include `draft`
    then `pick`; the `pick` hunk's `after` contains the guide draft's first line; the record's
    chapter 1 `planAtKeep` equals `planSection(plan.md, 1)`.
  - `old article`: a site whose plan.md and chapters/01.md exist without history → `pick` writes
    `baseline` events for them before `pick`, and no `edit`.
  - `mine` after the author changed `chapters/01.md` → an `edit` by `author` then `mine`.
  - state: after editing chapter 1's `answers:` line, `planChanged` true for 1, false for 2; after
    `fits <slug> 1`, false; editing the article's `reader:` line leaves it false; `fits` on an
    unkept chapter exits 1.
- [ ] **Step 2: Run** groups `steps` and `state` — Expected: FAIL.
- [ ] **Step 3: Implement** as in Interfaces.
- [ ] **Step 4: Run** the whole suite — Expected: all pass.
- [ ] **Step 5: Commit** `Writer tool: every step in the history; plan changed since kept, fits`.

### Task 3: The console turn and proposals (`ask`, `apply`, `reject`, `converse`, `conversation`)

**Files:**
- Create: `/tools/writer/lib/console.pg`, `/tools/writer/prompts/ask.md`
- Create: `/tools/writer/test/replies/ask.json`, `ask-dropped.json`, `ask-none.json`
- Create: `/tools/writer/test/t_console.pg` (group `console`); Modify: `run.pg`, `article.pg`,
  README, `/tools/writer/defaults` config models (`ask: "sonnet"`) if models are listed there

**Interfaces:**
- Consumes: Task 1 (`appendEvent`, `readEvents`, `noteOutside`, `recordStep`), `askClaude`, `fill`.
- Produces:
  - `article ask <slug> "<request>" [--file F] [--from L:C --to L:C]`. Schema (step `ask`):
    `{reply: string, why: string, changes: [{file, before, after}]}`, required all three,
    `allowEmpty: ["why", "changes"]`. Tools and dirs as the `code` step has. Prompt `ask.md` with
    `{{plan}}`, `{{fileName}}`, `{{file}}`, `{{selection}}` (or "(none)"), `{{conversation}}`
    (last 12 turns: `Author: …` / `Claude: …` / `(proposal: <outcome>)`), `{{changeable}}` (the
    files a change may name), `{{request}}`.
  - Each change checked: file changeable (else "not a file the console may change"); `before`
    occurs once (else "its text is not in F" / "its text is in F N times"), except a change whose
    file is the selection's and whose `before` is the selection text: it gets `from`/`to` and
    needs no uniqueness. Dropped ones go in `dropped: [{file, why}]`.
  - A pending proposal is superseded first: event `superseded {proposal}`.
  - Events: `ask {by:"author", request, file, selection:{from,to,text}|none, prompt, model, reply,
    proposal: id|none}` then, when changes were asked, `proposal {by:"claude", id, ask, why,
    changes, dropped}`; none left after the checks → `failed {proposal, why:"no change matched"}`.
    The proposal's id is its event id.
  - `proposal.json`: `{id, why, changes, dropped}` or `null`.
  - Output, last line: `{"reply":…, "proposal": {id, why, changes, dropped} | null}`.
  - `article apply <slug> <id>`: id must be pending (else exit 1 "no pending proposal <id>");
    `noteOutside`; each change placed at its range when the text there is still `before`, else
    where `before` occurs once, else the whole apply fails (event `failed {proposal, why}`,
    `proposal.json` = `null`, exit 1, no file written); overlapping changes in one file fail the
    same way; applied from the end of each file; `recordStep(…, "accepted", "author", {proposal},
    files)`; `proposal.json` = `null`; prints `applied N change(s) to <files>`.
  - `article reject <slug> <id>`: event `rejected {proposal}`, `proposal.json` = `null`.
  - `article converse <slug> --new`: event `conversation-new`.
  - `article conversation <slug> --json`: `{turns: [{request, reply, file, selection, proposal,
    outcome}], proposal}` since the last `conversation-new`; `outcome` one of `accepted`,
    `rejected`, `superseded`, `failed`, `pending`, `""` (no proposal).

- [ ] **Step 1: Write the failing tests** (`FAKE_CLAUDE_LOG` to read the prompt; replies:
  `ask.json` changes chapter 1's first sentence (the fixture's exact text) in `chapters/01.md`;
  `ask-dropped.json` has a change in `plan.md` that matches, one whose `before` is absent, one on
  `chapters/01-guide.md`, one on `../record.json`; `ask-none.json` has `changes: []`):
  - `ask` prints the reply and a proposal with one change; `proposal.json` holds it; events `ask`
    then `proposal`; the prompt holds the request, plan.md's title and the file text.
  - `selection`: `--file chapters/01.md --from 1:0 --to 1:N` → the prompt holds the selected text.
  - `selection after é`: a line `«é» The VM first` with the selection on `The VM` (byte columns)
    → the prompt holds exactly `The VM`.
  - `dropped changes` (variant `dropped`): one change kept, three dropped with their reasons.
  - `ask-none` (variant `none`): `proposal` null, no `proposal.json`, an `ask` event.
  - a second `ask` → `superseded` event for the first id.
  - `apply` → `chapters/01.md` changed, events `accepted` with a hunk, `proposal.json` null;
    `apply` again → exit 1.
  - `apply after the author's edit`: insert two lines at the top of the file after `ask` with a
    selection → `apply` still changes the selected text (fallback "occurs once"); change the
    selected text itself → `apply` exits 1, `failed` event, file unchanged.
  - after `apply`, the author edits `chapters/01.md` and runs `edited` → the `edit` has
    `follows == <id>`.
  - `reject` → `rejected` event; `conversation --json` lists the turns with outcomes `accepted`,
    `rejected`, `superseded`; after `converse --new` → `turns` empty and the next prompt has no
    earlier turn; 13 turns → the prompt holds only the last 12.
- [ ] **Step 2: Run** group `console` — Expected: FAIL (unknown command `ask`).
- [ ] **Step 3: Implement** `lib/console.pg`, `prompts/ask.md` (Claude answers briefly; proposes
  changes only when the request asks for a change; `before` copied exactly from the file; an
  insertion repeats a nearby passage in `before`; never changes drafts), the dispatch and usage.
- [ ] **Step 4: Run** the whole suite — Expected: all pass.
- [ ] **Step 5: Commit** `Writer tool: the console turn and its proposals`.

### Task 4: The app's console model

**Files:**
- Create: `/examples/Writer/model/console.h`, `/examples/Writer/model/console.cpp`
- Modify: `/examples/Writer/model/state.h/.cpp` (`Chapter.planChanged`), `/CMakeLists.txt`
  (console.cpp in Writer and `WRITER_MODEL_SOURCES`; console.cc in test_writer)
- Create: `/test/writer/console.cc`; Modify: `/test/writer/state.cc`

**Interfaces:**
- Consumes: Task 3's JSON (`conversation --json`, `ask` last line), Task 2's `planChanged`.
- Produces (namespace `writer`):
  - `struct Change { std::string file, before, after; };`
    `struct Dropped { std::string file, why; };`
    `struct Proposal { std::string id, why; std::vector<Change> changes; std::vector<Dropped> dropped; };`
    `struct Turn { std::string request, reply, file, selection, outcome; };`
    `struct Conversation { std::vector<Turn> turns; std::optional<Proposal> pending; };`
    `struct Selection { std::string file; size_t fromLine, fromColumn, toLine, toColumn; std::string text; };` (0-based, from `TextBuffer`)
  - `std::optional<Conversation> parseConversation(const Json&)`;
    `std::optional<Proposal> parseProposal(const Json&)` (nullopt for `null`);
    `std::optional<std::string> askReply(const Json&)` (the `reply` of an `ask` line).
  - `std::vector<std::string> askArgs(const std::string& slug, const std::string& request, const std::string& file, const std::optional<Selection>&)`:
    `{"ask", slug, request}` + `{"--file", file}` when file is not empty + `{"--from", "L:C",
    "--to", "L:C"}` with L = line + 1.
  - `std::string conversationText(const Conversation&)`: per turn `**You:** request` (with
    `> selection` first line when any), `**Claude:** reply`, and `_accepted_` etc. when an outcome.
  - `std::string proposalText(const Proposal&)`: per change `file`, then `- ` before-lines and
    `+ ` after-lines; then `not proposed: file: why` per dropped.
  - `std::string selectionLabel(const Selection&)`: `About lines A–B: «first 40 bytes…»` (one line:
    `About line A: …`); cut on a UTF-8 boundary.
  - `std::vector<std::string> editedArgs(const std::string& slug, const FileEntry&, bool outside)`:
    `{"edited", slug, rel}` for Plan/Kept/Code (`rel`), `{"edited", "-", <file name>}` for Writer;
    `{}` for others; `"--outside"` appended when asked.
  - `Chapter.planChanged` (bool) parsed by `parseState`.

- [ ] **Step 1: Write the failing tests** in `console.cc`: `ParsesConversation` (two turns,
  outcomes, a pending proposal), `NullProposalIsNone`, `AskArgsByteColumns` (selection
  `{0,4}`–`{1,2}` → `--from 1:4 --to 2:2`; no selection → no `--from`), `ProposalTextMarksLines`
  (`"- a\n+ b"`), `SelectionLabelCutsOnACodePoint` (`é` at byte 39–40 not split),
  `EditedArgsByKind` (Kept → rel, Writer → `-`, Draft → empty, outside flag); in `state.cc`
  `ParsesPlanChanged`.
- [ ] **Step 2: Run** `make -j4 test_writer && ./test_writer` in `/release` — Expected: FAIL to
  build (no `console.h`).
- [ ] **Step 3: Implement** `console.h/.cpp` and the state field.
- [ ] **Step 4: Run** `./test_writer` — Expected: all pass (44 + new).
- [ ] **Step 5: Commit** `Writer model: the console's conversation, proposals and selection`.

### Task 5: Enter sends in a multi-line field

**Files:**
- Modify: `/src/Engine/UI/texteditor/texteditor.h` (`bool submitOnEnter = false;`),
  `/src/Engine/UI/texteditor/texteditor.cpp` (Return: `singleLine or (submitOnEnter and not
  shift)` sends `TextEditorSubmitted`; Shift+Return with `submitOnEnter` inserts a new line)
- Test: `/test/texteditor.cc`

- [ ] **Step 1: Write the failing tests** `TextEditorWidget.SubmitOnEnterSends` (multi-line,
  `submitOnEnter`: Return sends `TextEditorSubmitted`, text unchanged) and
  `TextEditorWidget.SubmitOnEnterShiftEnterBreaksTheLine` (Shift+Return: a new line, no event), next
  to `SingleLineEnterSubmits`.
- [ ] **Step 2: Run** `make -j4 t1 && ./t1 --gtest_filter='TextEditorWidget.*'` — Expected: FAIL
  to build (no member `submitOnEnter`).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./t1` — Expected: all pass (521 + 2).
- [ ] **Step 5: Commit** `TextEditor: submitOnEnter, Enter sends and Shift+Enter breaks the line`.

### Task 6: The outline and the console on the article screen

**Files:**
- Create: `/examples/Writer/ui/consoleview.cpp` (outline, console, proposal card, their layout)
- Modify: `/examples/Writer/ui/writerview.h/.cpp`, `/examples/Writer/ui/articleview.cpp`,
  `/examples/Writer/ui/script.cpp` (`key ctrl+l`, `key shift+enter`, `select L:C L:C` steps),
  `/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 (all), Task 5 `submitOnEnter`, Tasks 1–3 CLI.
- Produces (WriterSystem): `ConsoleW = 380.0f`; fields `conversationField` (read-only, Markdown),
  `proposalField` (read-only), `consoleInput` (`submitOnEnter`, no line numbers);
  `Conversation conversation`; `std::optional<Selection> consoleSelection`;
  `void loadConversation()`, `void sendAsk()`, `void layoutOutline(float x, float y0, float y1)`,
  `void layoutConsole(float x, float y0, float y1)`; `Listener<pg::OnSDLScanCode>`.

Behaviour (spec, "The app"):
- Article mode: the editor's width is `width - FilesW - ConsoleW`; the right column holds the
  outline (top, at most 40% of the column, scrolls) and the console (conversation box, the
  proposal card when pending: reason, `proposalField`, Accept / Reject; the selection label; the
  input; Send; New conversation).
- Outline rows: `N. title`, the `answers` line in small type, a state chip (`no draft`, `drafted`,
  `kept`) and, when `planChanged`, `plan changed` with a **Still fits** link running
  `fits <slug> <n>`. A click opens the chapter's kept file, else its first draft, else the plan.
  The strip's chapter chip shows `plan changed` too.
- Send (button or Enter in the input): empty input does nothing; saves the open file (as every
  command); the selection is the editor's when it has one and the open file is the selection's;
  runs `askArgs`; the input is emptied only when the run starts; the conversation shows
  "Claude is thinking…" while it runs.
- Ctrl+L in the editor: keyboard to the input, `consoleSelection` taken from the editor's buffer;
  Escape in the input: back to the editor.
- `onFinished`: `ask`, `apply`, `reject`, `converse`, `fits` → `loadConversation()` and
  `refreshState()`; `apply` success → changed files reloaded (the disk check) — the open file
  reloads when not dirty; failure → the log line.
- After every successful save of a tracked file, and when a file is opened with `--outside`:
  `runner->query(editedArgs(…))`; a failure goes to the log, never blocks.
- `openArticle` → `loadConversation()`; busy → Send, Accept, Reject, New conversation, Still fits
  off.

- [ ] **Step 1: Write the failing script** on the scratch site (`WRITER_ARTICLE=<a planned slug>`,
  `slow-claude.sh` → fake): open `chapters/01.md`, `select` the first sentence, `key ctrl+l`,
  `type` "Shorter", `key enter`, wait 7 s, screenshot (proposal card shown), click Accept, wait,
  `quit`. Check by `sh`: `history.jsonl` has `ask`, `proposal`, `accepted`; `chapters/01.md`
  holds `ask.json`'s new text. Run before implementing — Expected: FAIL (no `select` step, no
  console).
- [ ] **Step 2: Implement** the script steps, the fields, the layout, the handlers.
- [ ] **Step 3: Run** `make -j4 Writer` in `/release`, the script again — Expected: the checks
  pass; screenshot (`scratchpad/myshot.sh`) shows outline, conversation, card.
- [ ] **Step 4: Scripts for the rest:** `accept with unsaved text` (type in the editor without
  saving, then Send and Accept → the file holds both, `history.jsonl` has the author's `edit`
  before `accepted`); Reject; New conversation empties the box; Still fits clears the mark after a
  plan edit; `edited` after a save of `guide.md` writes `<writer>/history.jsonl`. Restore the
  scratch site after (`ideas.bak`, remove the history files the scripts made).
- [ ] **Step 5: Run** `./test_writer`, `./t1`, the tool suite — Expected: all pass.
- [ ] **Step 6: Commit** `Writer: the outline and the console on the article screen`.
