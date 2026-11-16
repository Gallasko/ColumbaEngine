# Writer App, Part 4: the Window — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `release/Writer`, a desktop app on the engine's UI showing layout B over the `article` tool: the pipeline strip and its main button, the files, the text editor, the log, the Ideas screen and the preview button, every step an `article` command run in the background.

**Architecture:** Everything the window decides is computed by plain C++ in `examples/Writer/model/` (tested in a new `test_writer` target, no window): the tool's JSON read into structs, the screen worked out from the app's state (`buildScreen`), the files and what is editable, the disk check and autosave clock, the command runner (one child process at a time on a worker thread, lines queued for the main thread), the preview launcher. A VM-free process runner is taken out of `os.call` into `src/Engine/Helpers/process.cpp` so the app and the tools share it. The ECS view in `examples/Writer/ui/` only draws a `Screen` and turns clicks into actions; it is updated in place, never rebuilt.

**Tech Stack:** C++17, the engine's ECS UI (`makeSimple2DShape`, `makeTTFText`, `ClippedTo`, `TextEditorComponent`), `Helpers/json.hpp` (nlohmann), posix_spawn, gtest.

**Spec:** `/home/corse/Documents/PgEngine/docs/superpowers/specs/2026-11-16-writer-app-design.md` (Part 4; Part 1 for the JSON).

## Global Constraints

- Branch `Chronicle` in `/home/corse/Documents/PgEngine`, no worktree, no `git stash`, no whole-file rewrites of files others may edit (`CMakeLists.txt`: Edit only). Builds: `make -j4 <target>` in `/release`, `cmake .` there after adding targets. Commit, never push.
- The tool: `<engine>/release/PgCompilerBootstrap <engine>/tools/writer/article.pg <args>`; `<engine>` is the repository root the app runs from (the folder holding `tools/writer/article.pg`, found from the current directory upwards); the site is `$ARTICLE_SITE` or `/home/corse/Documents/AstroTest`, passed to every command as `ARTICLE_SITE`. Both shown in the top bar's tooltip.
- A query's answer (`state`, `articles --json`, `ideas list --json`) is its last non-empty output line parsed as JSON; anything else is a failure, whatever the exit code. A command fails when its exit code is not 0 or a line of its output, ANSI colour codes removed, contains `[Error]: Runtime error occurred` (the engine exits 0 on a runtime error).
- One command at a time in the whole app: while one runs, the other command buttons are disabled with the reason "a command is running"; editing, opening, switching article and screen stay available.
- Editable: `plan.md`, `chapters/NN.md`, `code/NN.md`, `<writer>/guide.md`, `<writer>/voices.md`, `<writer>/questions.md`. Read-only: drafts `chapters/NN-<voice>.md`, the published article, the posts page.
- Chip colours: done green, waiting for the author amber and outlined, running blue, to do grey.
- Autosave 2 s after the last edit; Ctrl+S saves; the disk checked every 1 s: changed and no unsaved edit → reload; changed with unsaved edits → the bar "changed on disk: reload / keep mine". Before any command, a dirty editable open file is saved.
- Confirm before: "Redraft chapter n" (`draft <slug> <n> --again`), "Find the code again" (`code <slug> <n>` when `code/NN.md` exists), "Keep this draft" when the kept file exists, is not that draft's text, and is the author's own (`kept == "mine"`) or edited (`edited` true) → `pick <slug> <n> <voice> --replace`. "A new plan beside this one" (`plan <id> --again`) asks nothing.
- Preview: `http://localhost:4321/`; nothing answers → `npm run dev` in the site (a child stopped when the app closes), wait until it answers (at most 60 s, said in the log); then `xdg-open http://localhost:4321/preview/<slug>/` plus `?draft=NN-<voice>` when a draft is open.
- Closing the app while a command runs stops it (SIGTERM to its process group) and prints that to stderr (my call, from the spec's "builder's choice").

## Review Focus

1. A command printing a partial line then pausing (Claude thinking for a minute): the part shows when the line ends, the window never waits for it (Task 4: a test with `printf a; sleep; printf 'b\n'`).
2. The author typing while a command rewrites the file open in the editor: no keystroke lost — the bar asks, the file is not reloaded under the cursor (Task 3's `diskVerdict` test; Task 6 checked by hand with a fake tool).
3. `plan.md` half typed so `state` fails: the strip keeps the last good state and the log says why (Task 2: `applyQuery` keeps the old state on failure).
4. A chapter's drafts named by voices not in `voices.md` (a voice removed): the file list shows what is on disk, the tool's `drafts` list decides the chips (Task 3: files listed from the folder, test with an unknown voice file).
5. The app closed while `npm run dev` or a command runs: no orphan left (Task 1: `stop` kills the group; Task 5: the server stopped in the destructor; Task 4: the runner's destructor stops the command).

---

### Task 1: The process runner (`src/Engine/Helpers/process.{h,cpp}`), `os.call` on it

**Files:** Create `src/Engine/Helpers/process.h`, `src/Engine/Helpers/process.cpp`, `test/pgcompiler/unit/test_process.cc`; Modify `src/Engine/Helpers/osmodule.cpp` (`nativeCall` uses `process::run`; `openPipe`/`closeEnd`/`exchange` move to process.cpp), `CMakeLists.txt` (`process.cpp` beside every `osmodule.cpp`: PgCompilerBootstrap, PgCompiler, test_compiler; the test file in test_compiler).

**Interfaces — Produces:**
```cpp
namespace pg::process {
struct Options {
    std::string input;                                           // written to stdin, then closed
    std::string cwd;                                             // "" = this process's
    std::vector<std::pair<std::string, std::string>> env;        // added to / replacing this environment
    std::function<void(const std::string& chunk, bool isErr)> onOutput;   // called as output arrives (worker thread)
    std::function<void(int pid)> onStart;                        // the child's pid, once started
    bool ownGroup = false;                                       // the child leads a new process group
};
struct Result { int code = -1; std::string out, err; };          // 127 + reason in err: could not start; 128+n: signal n
Result run(const std::vector<std::string>& argv, const Options& options);   // argv[0] looked up in PATH
int start(const std::vector<std::string>& argv, const std::string& cwd);    // detached: own group, stdio to /dev/null, returns pid or -1
void stop(int pid);                                              // SIGTERM to its group, reaped; SIGKILL after 3 s
}
```
`run` with an `onOutput` still fills `out`/`err`. Not compiled on Windows (stubs returning 127 / -1).

- [ ] **Step 1: Write the failing tests** (`ProcessRun.*` in test_process.cc)
```
CodeAndOutputs: run({"sh","-c","printf out; printf err >&2; exit 3"}) → code 3, out "out", err "err"
InputAndCwd: run({"cat"}, {input:"abc"}).out == "abc"; run({"pwd"}, {cwd:"/tmp"}).out == "/tmp\n"
EnvAdded: run({"sh","-c","printf %s \"$PG_T\""}, {env:{{"PG_T","x"}}}).out == "x"
CannotStart: run({"/no/such/program"}) → code 127, err contains "/no/such/program"
ChunksArriveAsTheyCome: sh -c "printf a; sleep 0.4; printf b": onOutput receives "a" at < 0.3 s after start (steady clock), the whole result "ab"
StopKillsTheGroup: pid = start({"sh","-c","sleep 30 & sleep 30"}, ""); stop(pid) returns in < 4 s; kill(-pid, 0) fails with ESRCH after
OwnGroupPidGiven: run with ownGroup and onStart → onStart called once with pid > 0, getpgid(pid) == pid while running (checked inside onStart)
```
- [ ] **Step 2: Run** `make -j4 test_compiler && ./test_compiler --gtest_filter='ProcessRun.*'` in /release — Expected: does not build (process.h missing).
- [ ] **Step 3: Implement** process.cpp (the poll loop of `exchange` with `onOutput` called per read; `POSIX_SPAWN_SETPGROUP` for `ownGroup` and `start`; `posix_spawnp`; env built from `environ` plus the pairs); `nativeCall` builds argv (string → `{"/bin/sh","-c",cmd}`) and calls `run`, its error messages unchanged.
- [ ] **Step 4: Run** `./test_compiler` — Expected: all pass, `OsModule*` tests unchanged.
- [ ] **Step 5: Commit** "Process runner: os.call's spawn code as a helper, with output as it comes and process groups".

### Task 2: The tool's JSON and the screen (`examples/Writer/model/state.{h,cpp}`, `screen.{h,cpp}`), the `test_writer` target

**Files:** Create `examples/Writer/model/state.h/.cpp`, `examples/Writer/model/screen.h/.cpp`, `test/writer/maintest.cc`, `test/writer/state.cc`, `test/writer/screen.cc`; Modify `CMakeLists.txt` (target `test_writer` built as `test_chronicle` is: gtest, ColumbaEngine, include `examples/Writer` and `test`; sources the Writer model files, `src/Engine/Helpers/process.cpp`, the test files).

**Interfaces — Produces** (namespace `writer`):
```cpp
struct NextStep { std::string step; int n = 0; std::string label; std::vector<std::string> args; bool needsAuthor = false; };
struct Chapter { int n; std::string title, code; bool hasKept = false, hasCode = false; std::vector<std::string> drafts;
                 std::string kept;            // "" (null), "mine" or a voice
                 bool edited = false; int markers = 0; };
struct ArticleState { std::string slug, title, theme; std::vector<Chapter> chapters; bool published = false;
                      std::string publishedPath; int posts = 0; NextStep next; };
struct ArticleEntry { std::string slug, title; NextStep next; };
struct Idea { int id; std::string title, question, why, theme, status, slug; };
std::optional<nlohmann::ordered_json> lastJsonLine(const std::string& output);  // last non-empty line, parsed
bool commandFailed(int code, const std::string& output);   // the Global Constraint's rule
std::optional<ArticleState> parseState(const nlohmann::ordered_json&);           // none on a missing field / wrong type
std::optional<std::vector<ArticleEntry>> parseArticles(const nlohmann::ordered_json&);
std::optional<std::vector<Idea>> parseIdeas(const nlohmann::ordered_json&);       // the ideas.json object
std::string stripAnsi(const std::string&);

enum class ChipKind { Done, Author, Running, Todo };
struct Chip { std::string label; ChipKind kind; std::string opens; };   // opens: a path relative to the article folder, or "posts"
struct MainButton { std::string label; std::vector<std::string> args; bool enabled; std::string reason; std::string confirm; };
struct AppState { std::optional<ArticleState> article; std::string stateError;   // the last query's failure, "" when fine
                  std::string openPath;      // relative to the article folder ("chapters/01-guide.md"), "" none
                  bool busy = false; std::vector<std::string> runningArgs; };
struct Screen { std::vector<Chip> chips; MainButton main; std::string title; };
Screen buildScreen(const AppState&);
void applyQuery(AppState&, int code, const std::string& output);   // a `state` answer: replaces article, or keeps it and sets stateError
```
Chips: "Plan" (Done once a state exists, opens `plan.md`), one a chapter "1. <title>" (Done when `kept` is not "", Author when `next.n` is it and `next.needsAuthor` or next is `write`, Running when `runningArgs[1..2]` name it, else Todo; opens `chapters/NN.md` when it exists, else its first draft, else nothing), "Stitch" (Done when `published` and next is not `stitch`; opens `publishedPath`), "Share" (Done when `posts > 0`; opens `"posts"`). Running wins over the others.
Main button from `next`: `draft`/`stitch`/`share`/`mine`/`pick` with `needsAuthor == false` → label from `next.label` capitalised, `args = next.args`; `pick` with `needsAuthor` → "Keep this draft", args `next.args + voice` when `openPath` is a draft of chapter `next.n`, else disabled, reason "open a draft to keep it"; and `confirm` = "Chapter n holds your text: put the <voice> draft over it?" plus `--replace` in args when the chapter `hasKept` and (`kept == "mine"` or `edited`); `write` → disabled, label "Edit chapters/NN.md", reason "write the chapter, then keep it"; `done` → disabled, "Done: commit and deploy the site". `busy` → disabled, reason "a command is running".

- [ ] **Step 1: Write the failing tests** — state.cc: the real state line of `when-can-a-compiler-delete-a-b` (copied from `article state` output into the test, `next` = pick 1 needsAuthor) parses with 6 chapters, chapter 1 drafts `brief, guide, story`; `lastJsonLine("8 bytes per Value...\n{\"a\":1}\n\n")` gives `{a:1}`; a last line `[Error]...` → none; `commandFailed(0, "...\x1b[31m[Error]: Runtime error occurred\x1b[0m\n")` true, `commandFailed(0,"ok\n")` false, `commandFailed(1,"")` true; a state missing `next` → none; `parseIdeas` on a two-idea object. screen.cc: the chip kinds and main button for each `next.step` above (one test a case), `pick` needing the author with `openPath` `chapters/01-guide.md` → args `pick slug 1 guide`, with `chapters/02-guide.md` open → disabled; the replace confirm when `kept == "mine"`; busy disables; `applyQuery` with a failing answer keeps the old article and sets `stateError` (Review Focus 3).
- [ ] **Step 2: Run** `cmake . && make -j4 test_writer` — Expected: fails to build (sources missing).
- [ ] **Step 3: Implement** state.cpp and screen.cpp.
- [ ] **Step 4: Run** `./test_writer` — Expected: all pass.
- [ ] **Step 5: Commit** "Writer: the tool's JSON and what the window shows".

### Task 3: Files, editing rules, disk and autosave (`examples/Writer/model/files.{h,cpp}`)

**Files:** Create `examples/Writer/model/files.h/.cpp`, `test/writer/files.cc`; Modify `CMakeLists.txt` (test_writer sources).

**Interfaces — Produces:**
```cpp
enum class FileKind { Plan, Kept, Draft, Code, Published, Posts, Writer };   // Writer: guide/voices/questions
struct FileEntry { std::string label, path; FileKind kind; int chapter = 0; std::string voice; bool editable; };
// path: absolute. Listed from disk: plan.md, plan-new.md; per plan chapter its NN.md, NN-*.md, code/NN.md; then the
// writer's guide.md, voices.md, questions.md. Missing files are not listed (a chapter row still gets "Write my own")
std::vector<FileEntry> articleFiles(const std::string& writerDir, const ArticleState&);
bool isEditable(FileKind);
std::string draftParam(const FileEntry&);             // "01-guide" for a draft, "" otherwise
std::string previewUrl(const std::string& slug, const std::string& draft);   // http://localhost:4321/preview/<slug>/[?draft=..]
std::optional<std::string> readFile(const std::string& path);
bool writeFile(const std::string& path, const std::string& text);   // whole file, via <path>.tmp then rename
enum class DiskVerdict { Same, Reload, Ask };
DiskVerdict diskVerdict(const std::string& known, const std::optional<std::string>& onDisk, bool dirty); // a removed file: Ask when dirty, else Same
struct Autosave { void edited(double ms); bool due(double ms) const; void saved(); double last = -1; };   // due 2000 ms after the last edit
std::string confirmQuestion(const std::vector<std::string>& args, const ArticleState&);  // "" when nothing to ask
std::string writeMyOwn(const std::string& writerDir, const std::string& slug, int n);   // creates chapters/NN.md empty if missing, returns its path
```
`confirmQuestion`: `draft … --again` → "Redraft chapter n? Its drafts are written anew."; `code <slug> <n>` when that chapter `hasCode` → "Find the code again for chapter n? code/NN.md is written anew."; others "" (the pick confirm comes from `MainButton.confirm`).

- [ ] **Step 1: Write the failing tests** (temporary writer folders): the listing order and kinds for a plan of 2 chapters with `01.md`, `01-guide.md`, `01-oldvoice.md` (a voice not in voices.md, listed: Review Focus 4), `code/02.md`; drafts not editable, kept editable; `draftParam`; `previewUrl` both forms; `writeFile` then `readFile` round trip and no `.tmp` left; `diskVerdict`: same → Same, changed clean → Reload, changed dirty → Ask (Review Focus 2), removed clean → Same; `Autosave` due at 2000 and not 1999 after the last of two edits; `confirmQuestion` for the two cases and a plain draft; `writeMyOwn` creates an empty file once and never empties an existing one.
- [ ] **Step 2: Run** `make -j4 test_writer` — Expected: fails to build.
- [ ] **Step 3: Implement** files.cpp.
- [ ] **Step 4: Run** `./test_writer` — Expected: all pass.
- [ ] **Step 5: Commit** "Writer: the article's files, what is editable, disk check and autosave".

### Task 4: The command runner (`examples/Writer/model/runner.{h,cpp}`)

**Files:** Create `examples/Writer/model/runner.h/.cpp`, `test/writer/runner.cc`; Modify `CMakeLists.txt`.

**Interfaces — Produces:**
```cpp
struct LineSplitter { std::vector<std::string> feed(const std::string& chunk); std::string flush(); std::string partial; };
struct RunnerEvent { enum Kind { Line, Finished } kind; std::string text; bool isErr = false;   // Line: one line, ANSI removed
                     int code = 0; bool failed = false; std::string output; std::vector<std::string> args; };  // Finished
class CommandRunner {
public:
    CommandRunner(std::vector<std::string> prefix, std::vector<std::pair<std::string, std::string>> env);  // prefix: {bootstrap, article.pg}
    ~CommandRunner();                         // a running command stopped (its group), "stopped <args> as the app closed" on stderr
    bool start(const std::vector<std::string>& args);   // false while busy
    bool busy() const;
    std::vector<RunnerEvent> poll();          // main thread: what arrived since the last poll
    // A query: run now on the calling thread, never busy-blocked (state takes ~60 ms)
    process::Result query(const std::vector<std::string>& args) const;
};
```
`Finished.failed` uses `commandFailed`. The worker runs `process::run` with `ownGroup`, keeping the pid for the destructor.

- [ ] **Step 1: Write the failing tests** (prefix `{"sh","-c", <script>, "sh"}` so args become `$1…`): `LineSplitter` on "a\nb" then "c\n" → ["a"], ["bc"]; `\r\n` gives "a"; a run printing `printf a; sleep 0.5; printf 'b\n'` shows no Line before 0.4 s and "ab" after, and `poll` never blocks (each call < 5 ms) (Review Focus 1); `start` while busy → false; Finished carries code and `failed` for exit 2 and for a runtime-error line with exit 0; a destructor during `sleep 30` returns in < 4 s and the child is gone (Review Focus 5); `query` returns the output of a quick command while a long one runs.
- [ ] **Step 2: Run** — Expected: fails to build.
- [ ] **Step 3: Implement** runner.cpp (a mutex-guarded vector of events; the worker thread joined in the destructor and when a new command starts after the last finished).
- [ ] **Step 4: Run** `./test_writer` — Expected: all pass.
- [ ] **Step 5: Commit** "Writer: one command at a time on a worker thread, its lines as they come".

### Task 5: The preview launcher (`examples/Writer/model/preview.{h,cpp}`)

**Files:** Create `examples/Writer/model/preview.h/.cpp`, `test/writer/preview.cc`; Modify `CMakeLists.txt`.

**Interfaces — Produces:**
```cpp
bool siteAnswers(int port, int timeoutMs);       // a TCP connect to 127.0.0.1:<port> succeeds
class PreviewLauncher {
public:
    PreviewLauncher(std::string siteDir, int port = 4321, std::vector<std::string> server = {"npm", "run", "dev"},
                    std::vector<std::string> opener = {"xdg-open"});
    ~PreviewLauncher();                           // the server it started stopped (process::stop)
    void open(const std::string& url);            // returns at once; a worker: start the server when nothing answers, wait ≤ 60 s, then opener + url
    std::vector<std::string> poll();              // log lines: "starting the site (npm run dev)…", "the site answers", "opened <url>", or "the site did not answer in 60 s"
};
```
- [ ] **Step 1: Write the failing tests:** `siteAnswers` true on a port the test listens on (a socket bound to 127.0.0.1:0, its port read back), false on a closed one; a launcher whose server is `{"sh","-c","sleep 30"}` and port closed, with the wait shortened by a constructor-free setter `setWaitMs(300)` for tests, logs "did not answer"; with the port listened on, the opener `{"sh","-c","printf %s \"$1\" > <tmpfile>","sh"}` writes the url and the server is never started; the destructor stops a started server (Review Focus 5).
- [ ] **Step 2: Run** — Expected: fails to build.
- [ ] **Step 3: Implement** preview.cpp (`process::start` for the server and the opener).
- [ ] **Step 4: Run** `./test_writer` — Expected: all pass.
- [ ] **Step 5: Commit** "Writer: the preview launcher".

### Task 6: The window, article screen (`examples/Writer/`, target `Writer`)

**Files:** Create `examples/Writer/main.cpp`, `application.h/.cpp`, `ui/writerview.h/.cpp` (the `WriterSystem`: layout, pools, clicks), `ui/pieces.h/.cpp` (a rect + text "piece" placed or emptied in place, as the editor's pools); Modify `CMakeLists.txt` (target `Writer` beside `TextEditorDemo`: the model sources, `process.cpp`, ColumbaEngine).

**Interfaces — Consumes:** Tasks 2–5. **Produces:** `WriterSystem` holding `AppState`, the `CommandRunner`, the `PreviewLauncher`, the editor entity, the log (last 200 lines, 6 shown).

Window 1280×800, resizable; on `ResizeEvent` every region is re-placed (not rebuilt). Regions: top bar 40 px (article title, the menu is Task 7, **Ideas**, **Preview ↗**); strip 48 px (chips left to right, the main button on the right, its reason under it in small text); files 260 px on the left (rows from `articleFiles`, the open one marked, "Write my own" on each chapter without `NN.md`, "Redraft" and "Find the code again" on each chapter row that has drafts / code); the editor; status line 22 px ("saved" / "unsaved", "N markers left", "line L"); log 130 px (stderr lines and failures red, a failure's last line repeated as "failed: …"). Fonts: "editor" for the editor, Inter for the rest. Clicks: the view keeps hit areas from the last layout; a click runs the action. A confirm shows as a bar over the strip: the question, **Yes**, **Cancel**.

Flow: start → `articles --json`, open the first article (`state`), open `next`'s file or `plan.md`. A command: save the dirty open file, `runner.start`, `busy`, the chip Running; on Finished: log "done" / "failed: …", `state` again (`applyQuery`), file list refreshed. Every second: `diskVerdict` on the open file → reload, or the bar "changed on disk: reload / keep mine". Read-only files: `readOnly = true`, the status line says "read-only: keep this draft to edit it" for drafts. The Share chip (`opens == "posts"`) shows a read-only page made from `record.json`'s `posts` (each: `platform`, `where`, `title`, then `text`). The engine and site folders: the first log line ("engine <path> · site <path>") and the top bar title's tooltip.

- [ ] **Step 1:** Implement; `cmake . && make -j4 Writer`.
- [ ] **Step 2: Check by hand** with a copy of the site in the scratchpad (`ARTICLE_SITE=<copy>`, its `writer/config.json` `claude` pointed at `tools/writer/test/fake-claude.sh`, so no Claude call), screenshots (`xwd -name Writer`) kept in the workspace: the strip on the real article's copy (chapter 1 amber, main button disabled "open a draft to keep it"); open `01-guide.md` → "Keep this draft" enabled → it runs `pick`, the log shows its lines, chapter 1 turns green, `01.md` opens editable; type, wait 2 s → "saved"; edit `01.md` from a shell while it is dirty → the bar; "Redraft" asks first; "Write my own" on chapter 2 makes `02.md`; the window stays responsive while a command runs (a fake claude that sleeps 5 s). Run with `timeout -s KILL`.
- [ ] **Step 3: Commit** "Writer: the window — pipeline, files, editor, log".

### Task 7: The Ideas screen, the articles menu, the preview button; a single-line editor

**Files:** Modify `src/Engine/UI/texteditor/texteditor.h/.cpp` (`bool singleLine`: Enter sends `TextEditorSubmitted{id}` and inserts nothing, pasted line breaks become spaces, no line numbers), `test/texteditor.cc`; Create `examples/Writer/ui/ideasview.h/.cpp`; Modify `examples/Writer/ui/writerview.*`.

**Interfaces — Produces:** `struct TextEditorSubmitted { _unique_id id; };`; the Ideas screen in place of the files + editor: ideas grouped by status (new, planned, written, declined), each with **Plan** (`plan <id>`) / **Decline** (`decline <id>`) on new ones and **Open** on planned/written ones with a slug (switches article); **Scan** (`ideas`), **Scan again** (`ideas --again`), a Days field (adds `--days N` when a whole number > 0), a Direction field (adds it as the last argument when not empty), **Add** with a title field (`idea "<title>"`). The top bar's title opens a menu of `articles --json` (title and next label a row); **A new plan beside this one** in the menu runs `plan <id> --again` for the open article's idea (found by `slug` in the ideas). **Preview ↗** calls `PreviewLauncher::open(previewUrl(slug, draftParam(open file)))`, its lines into the log.

- [ ] **Step 1: Write the failing tests** (texteditor.cc, the existing `EditorFixture`): `SingleLineEnterSubmits` (Enter → one `TextEditorSubmitted`, text unchanged), `SingleLinePasteJoinsLines` ("a\nb" → "a b").
- [ ] **Step 2: Run** `make -j4 t1 && ./t1 --gtest_filter='*SingleLine*'` — Expected: fails to build.
- [ ] **Step 3: Implement** the flag, then the Ideas screen and the menu.
- [ ] **Step 4: Run** `./t1` and `./test_writer` — Expected: all pass. **Check by hand** on the scratch copy: the Ideas screen lists the copy's 12 ideas; Add "A test idea" appears as new; Decline it; Scan with a direction runs `ideas "<direction>"` (fake claude); the menu switches article; Preview opens the browser on the real site's preview (`npm run dev` started when not running, stopped as the app closes: `pgrep -f "astro dev"` empty after).
- [ ] **Step 5: Commit** "Writer: the Ideas screen, the articles menu and the preview".
