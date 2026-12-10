# Script Playground Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A `/playground` page on the author's site where a first-time visitor writes PgScript, presses Run, and sees the
canvas, the log and (on request) the O0 bytecode.

**Architecture:** The page holds the editor, log and bytecode panel. Each Run makes a new sandboxed `<iframe>`
(`sandbox="allow-scripts"`, opaque origin) holding a fixed no-threads build of the Columba runner. The frame receives
the source by `postMessage`, writes it to `/program/main.pg` in `Module.preRun`, and the runner compiles it at O0 and
runs it. The runner talks back through plain output lines with an `@pg:` prefix, which the frame forwards to the page
by `postMessage` and the page's `log.js` turns into log entries. The engine gets two small seams, both off unless
someone sets them: a script error sink (errors reach the page even though web builds compile `LOG_ERROR` out) and a
hook error handler (the playground stops the program at the first handler error).

**Tech Stack:** C++17 engine (ColumbaEngine), Emscripten no-threads tree `/em-nothreads`, gtest (`t1` in `/release`),
plain JS ES modules with `node --test`, playwright-core for the headless check, Astro (AstroTest site).

**Spec:** `/docs/superpowers/specs/2026-12-10-script-playground-design.md`

## Global Constraints

- O0 only, interpreted. No natives compiled, no SSA or decoded dumps.
- No-threads web build only (`/em-nothreads`, `PG_NO_THREADS`). The frame needs no cross-origin isolation.
- One file, `/program/main.pg`. No imports of the visitor's own modules, no assets, no `project.sz`.
- The desktop runner, `columba --export-web` pages and Chronicle behave exactly as today. Both engine seams do nothing
  until set.
- The engine's error wording does not change (tests and desktop output match it). The page reshapes it.
- No code-editor library, no syntax colouring: a `<textarea>` with a line-number gutter.
- No Python anywhere (tools are PgScript, CMake or JS).
- Code comments ASCII only (no em dashes, no arrows, no multiplication sign).
- Builds: the user runs them. Give `make <target>` with no `-j` (never a bare `-j`). If the user lets the agent build,
  `-j4`.
- Commits: no `Co-Authored-By` line.
- Paths in docs and messages start with `/`.
- Start time per Run: up to about 3 s on a warm cache is acceptable. Above that, stop and report before going on.

## Review Focus

1. **A runtime error in a handler reports a line of `main.pg`**, not a line of the generated hook program. A visitor
   who wrote `onDelta` on line 12 expects "line 12". Test: Task 2, `playground_hook_test.handler_error_names_main_pg_line`.
2. **Firefox/Safari: an endless loop freezes the tab, and the visitor's code must survive the reload.** The page
   keeps the editor's text in `localStorage` on every edit (in try/catch) and restores it on load. Test: Task 6,
   `keeps the text across a reload`.
3. **The sandboxed frame has no IndexedDB.** The engine mounts IDBFS on every no-threads start; in an opaque origin
   `syncfs` fails. The program must still start (today's catch path sets `pgSavesReady`). Test: Task 7 check
   `square sample draws in the sandboxed frame`.
4. **Run pressed twice quickly, or while the frame is still loading**: the old frame's late messages must not land
   in the new run's log. The page ignores messages whose `event.source` is not the current frame. Test: Task 6,
   `ignores lines from a previous frame`.
5. **A script that prints a lot** (a `print` in `onDelta`, about 60 lines a second) must not make the page sluggish.
   The log keeps the last 500 entries. Test: Task 5, `keeps the last 500 entries`.

---

### Task 1: Script error sink in the compiler and VM

Errors the visitor must see are written with `LOG_ERROR`, which is compiled out of web Release builds
(`/src/Engine/logger.h`, `_LOG_OFF` under `__EMSCRIPTEN__`). This task adds an always-compiled sink that only the
script-facing error sites call.

**Files:**
- Create: `/src/Engine/Compiler/script_errors.h`, `/src/Engine/Compiler/script_errors.cpp`
- Modify: `/CMakeLists.txt` (add `script_errors.cpp` beside `compiler_debug.cpp` in both source lists, near lines 262
  and 383)
- Modify (call sites, `LOG_ERROR` becomes `LOG_SCRIPT_ERROR`, same scope and message):
  - `/src/Engine/Compiler/vm.h:445` (`VM::runtimeError`)
  - `/src/Engine/Compiler/vm_core.cpp` lines 167, 188 (lexer/parse exceptions), 427, 515, 760 (execution errors),
    937 (where it stopped)
  - `/src/Engine/Compiler/cparser.cpp:2161` (`CParser::errorAt`)
  - `/src/Engine/Interpreter/parser.cpp` lines 50, 293, 661
  - `/src/Engine/Compiler/ast/ast_compiler.cpp` lines 71, 85, 99, 148
- Create: `/test/scripterrors.cc` (add to `t1` sources, `/CMakeLists.txt` near line 2310)

**Interfaces:**
- Produces, in namespace `pg`:
  - `void setScriptErrorSink(std::function<void(const std::string& text)> sink);` (empty function = none)
  - `bool hasScriptErrorSink();`
  - `void reportScriptError(const std::string& text);` (does nothing without a sink)
  - macro `LOG_SCRIPT_ERROR(scope, msg)`: does what `LOG_ERROR(scope, msg)` does, and when a sink is set calls it with
    the text `pg::Strfy() << msg` builds. One expression, as the logger's macros are (a braceless `if` body takes it
    whole). `msg` is evaluated only when a sink is set or logging is on.

- [ ] **Step 1: Write the failing tests** in `/test/scripterrors.cc`:

```cpp
// Each test sets a sink collecting into a vector and clears it at the end
TEST(script_error_sink_test, a_syntax_error_reaches_the_sink)
{
    // vm.interpretFromText("var x = ;") is COMPILE_ERROR
    // lines has one entry containing "Syntax Error" and "at line 1"
}

TEST(script_error_sink_test, a_runtime_error_reaches_the_sink_with_where_it_stopped)
{
    // "fun f() { return 1 + none }\nf()" is RUNTIME_ERROR
    // some line contains the message; some line contains "[line 1] in f"; some contains "[line 2] in script"
}

TEST(script_error_sink_test, nothing_without_a_sink)
{
    // setScriptErrorSink({}); hasScriptErrorSink() is false; a failing script still returns COMPILE_ERROR
}

TEST(script_error_sink_test, a_good_script_reports_nothing)
{
    // "var x = 1 + 2" is OK, lines is empty
}
```

- [ ] **Step 2: Run them, expect a build failure** (`script_errors.h` missing)

Run: `make -C release t1 && release/t1 --gtest_filter='script_error_sink*'`

- [ ] **Step 3: Implement `script_errors.h/.cpp` and change the call sites listed above**

The sink is one file-static `std::function`. Check the exact wording of the two runtime tests against what the VM
prints, and adjust the test's substrings, not the VM's wording.

- [ ] **Step 4: Run them and the compiler suites, expect PASS**

Run: `release/t1 --gtest_filter='script_error_sink*' && release/t1`

- [ ] **Step 5: Commit**

```bash
git add src/Engine/Compiler/script_errors.h src/Engine/Compiler/script_errors.cpp CMakeLists.txt test/scripterrors.cc src/Engine/Compiler/vm.h src/Engine/Compiler/vm_core.cpp src/Engine/Compiler/cparser.cpp src/Engine/Interpreter/parser.cpp src/Engine/Compiler/ast/ast_compiler.cpp
git commit -m "engine: a script error sink, script errors reach it even where the logs are compiled out"
```

### Task 2: A hook error handler on the ECS

Every StandardSystem hook (init, load, execute, delta, event, and the function handlers made from `main.pg`) runs
through `runHook` in `/src/Engine/ECS/system.cpp:110`. On failure the callers log and carry on. This task adds one
optional handler the callers call after logging.

**Files:**
- Modify: `/src/Engine/ECS/entitysystem.h` (declaration and member), `/src/Engine/ECS/system.cpp` (the six callers of
  `runHook`, after their `LOG_ERROR` lines)
- Test: `/test/functionhook.cc` (new tests at the end, using the file's `writeProgram`-style helper for a `main.pg`)

**Interfaces:**
- Produces, on `pg::EntitySystem`:
  - `void setHookErrorHandler(std::function<void(const std::string& scriptName)> handler);`
  - the handler is called once per failed hook run, with the hook's script name, after its errors were logged (and
    reported to the script error sink of Task 1). Unset: nothing changes.

- [ ] **Step 1: Write the failing tests** in `/test/functionhook.cc`:

```cpp
TEST(playground_hook_test, a_failing_delta_handler_calls_the_handler)
{
    // main.pg: a system "S" with s.onDelta(fun() { var x = 1 + none })
    // ecs.setHookErrorHandler collecting names; run main.pg; step the ECS one frame (as the file's other onDelta tests do)
    // names.size() == 1
}

TEST(playground_hook_test, a_good_handler_never_calls_it)
{
    // s.onDelta(fun() { sysData.n = 1 }); step twice; names is empty
}

TEST(playground_hook_test, handler_error_names_main_pg_line)
{
    // The failing line is line 6 of main.pg; with a script error sink set (Task 1),
    // some reported line contains "[line 6]"
}
```

- [ ] **Step 2: Run them, expect a build failure** (`setHookErrorHandler` missing)

Run: `make -C release t1 && release/t1 --gtest_filter='playground_hook*'`

- [ ] **Step 3: Implement `setHookErrorHandler`** and call it from the six failure branches in `system.cpp` (the load
  hook's branch too, which logs one line only).

If `handler_error_names_main_pg_line` fails because the hook program's lines are not `main.pg`'s, stop and report:
fixing the line mapping is a change to `/src/Engine/ECS/functionhook.cpp` the user should see first.

- [ ] **Step 4: Run them and the ECS suites, expect PASS**

Run: `release/t1 --gtest_filter='playground_hook*:function*:hook_program*:standard*'`

- [ ] **Step 5: Commit**

```bash
git add src/Engine/ECS/entitysystem.h src/Engine/ECS/system.cpp test/functionhook.cc
git commit -m "ecs: a hook error handler, told when a system's hook fails"
```

### Task 3: The runner's playground mode, the bytecode listing and the samples

**Files:**
- Create: `/examples/Columba/playground.h`, `/examples/Columba/playground.cpp`
- Modify: `/examples/Columba/runneroptions.h` (one field), `/examples/Columba/application.cpp` (the start lambda,
  around lines 135-185)
- Modify: `/CMakeLists.txt`: add `playground.cpp` to every target that lists `application.cpp` (lines ~1637, ~1970,
  ~2003) and to `t1`
- Create: `/examples/Columba/playground/samples/square.pg`, `/examples/Columba/playground/samples/calculation.pg`
- Create: `/test/playground.cc` (add to `t1`)

**Interfaces:**
- Consumes: `setScriptErrorSink` (Task 1), `EntitySystem::setHookErrorHandler` (Task 2).
- Produces:
  - `RunnerOptions::playground` (`bool`, default false): the playground's run.
  - In `/examples/Columba/playground.h`, namespace `pg`:
    - `std::string bytecodeListing(EntitySystem& ecs, const std::string& script, bool& compiled);` the O0 listing of
      every function of `script`, as `PgCompilerBootstrap --dump-bytecode` prints it. It compiles only (a VM set up
      by `ecs.setupVm`, level O0, `printFinalBytecode = true`, `interpretFromFile(script, true)`), with `std::cout`
      sent to a string for the call and restored after, even on an exception. `compiled` false on a compile error.
    - `void writePlaygroundLine(std::ostream& out, const std::string& tag, const std::string& text);` writes one
      `@pg:<tag> <text>` line per line of `text` (a multi-line error becomes several lines with the same tag).
  - The line protocol, written by the runner in playground mode (stdout unless said):
    - `@pg:bc <line>`: one line of the bytecode listing, all of them before the run
    - `@pg:run`: main.pg is about to run (lines before it are the engine starting)
    - `@pg:error <line>` on stderr: a script error, from the sink
    - `@pg:stopped` on stderr: the program stopped on an error (main.pg's top level or a hook)
- ColumbaApp in playground mode, before running main.pg: sets the script error sink to
  `writePlaygroundLine(std::cerr, "error", text)`; sets the hook error handler to write `@pg:stopped` and call the
  file's `requestClose()` (on the web the main loop is cancelled after that frame, so the canvas keeps its last
  picture); writes the bytecode listing, then `@pg:run`. When main.pg itself fails it writes `@pg:stopped` before
  today's "failed to run" line. Each of these at most once a run (`@pg:stopped` once even if three hooks fail in the
  same frame).

- [ ] **Step 1: Write the samples.** Short, commented for someone who has never seen PgScript, in plain second
  person.
  - `calculation.pg`: a few variables, arithmetic, a function, a loop, `print` of each result. Draws nothing.
  - `square.pg`: one square on the canvas, made as in `/examples/Columba/samples/inline/main.pg:26-31`
    (`createEntity`, `Position`, `Viewport`, `Simple2DObject` "Square"), plus a system whose `onDelta` moves it so
    the visitor sees it is alive. One `print` so the log is not empty.

- [ ] **Step 2: Write the failing tests** in `/test/playground.cc`:

```cpp
TEST(playground_test, the_listing_names_every_function)
{
    // main.pg "fun add(a, b) { return a + b }\nprint(add(1, 2))"; compiled is true
    // listing contains "== add ==" (or the disassembler's header for add) and its header for "<script>"
}

TEST(playground_test, the_listing_of_a_broken_script)
{
    // "var x = ;" -> compiled is false; std::cout is still the console after the call
}

TEST(playground_test, a_multi_line_text_is_one_tagged_line_each)
{
    // writePlaygroundLine(out, "error", "a\nb") -> "@pg:error a\n@pg:error b\n"
}

TEST(playground_test, each_sample_compiles_and_runs)
{
    // For square.pg and calculation.pg: bytecodeListing compiles them; run each in an ECS as
    // programapi.cc's fixtures do, step a few frames; no script error reaches a sink
}
```

- [ ] **Step 3: Run them, expect a build failure**

Run: `make -C release t1 && release/t1 --gtest_filter='playground_test*'`

- [ ] **Step 4: Implement** `playground.h/.cpp`, the `RunnerOptions` field and the playground branch of
  ColumbaApp's start.

- [ ] **Step 5: Run them and the runner's suites, expect PASS**

Run: `release/t1 --gtest_filter='playground_test*:runner*:web_program*'`

- [ ] **Step 6: Check the desktop runner by hand.** With a `main.pg` that fails in `onDelta`, normal mode logs and
  keeps running (as today). There is no command-line switch for playground mode (the web main sets it).

Run: `make -C release Columba && release/Columba <scratch folder>/fails/main.pg` (window stays, errors repeat)

- [ ] **Step 7: Commit**

```bash
git add examples/Columba/playground.h examples/Columba/playground.cpp examples/Columba/runneroptions.h examples/Columba/application.cpp examples/Columba/playground/samples CMakeLists.txt test/playground.cc
git commit -m "columba: the playground mode, its line protocol, the bytecode listing and two samples"
```

### Task 4: The playground web build and its runner frame

**Files:**
- Create: `/examples/Columba/playgroundmain.cpp`
- Create: `/examples/Columba/playground/runner.html`
- Modify: `/CMakeLists.txt`: in the Emscripten section, only when `NOT WEB_THREADS`, targets `ColumbaPlayground` and
  `ColumbaPlaygroundWeb`

**Interfaces:**
- Consumes: `RunnerOptions::playground` (Task 3), `prepareWebRun` and `WebProgram` (`/examples/Columba/webprogram.h`).
- Produces:
  - `ColumbaPlayground`: `columba.js`, `columba.wasm`, `columba.data`. Linked as the export's link
    (`COLUMBA_WEB_LINK_FLAGS`, 8 MB stacks, `/CMakeLists.txt` ~1671), the engine files packed at `/engine` as in
    `COLUMBA_WEB_ENGINE_FILES_SZ`. `OUTPUT_NAME columba`.
  - `ColumbaPlaygroundWeb`: the folder `/em-nothreads/playground-web/` holding those three files plus everything in
    `/examples/Columba/playground/` except `check.mjs` and `*.test.mjs`.
  - `playgroundmain.cpp`: the fixed program `{"/program/main.pg", "", 0 /* O0 */, 960, 540, ""}` (no save name), then
    as `webmain.cpp` (chdir `/program`, static `ColumbaApp`), with `options.playground = true`.
  - `runner.html` messages. The frame posts to `parent` with target `'*'` (its own origin is opaque):
    - `{type: 'ready'}` once loaded, before `columba.js`
    - `{type: 'line', stream: 'out' | 'err', text}` for each `Module.print` / `Module.printErr`
    - `{type: 'abort', text}` from `Module.onAbort`
  - It accepts one `{type: 'run', source}` (from `parent` only), writes `source` to `/program/main.pg` in
    `Module.preRun` (`FS.mkdir('/program')` first), then loads `columba.js`. The canvas fills the frame, as
    `/examples/Columba/web/index.html.in` does (start from its CSS, drop the status overlay and the threads code).

- [ ] **Step 1: Write `playgroundmain.cpp`, `runner.html` and the two targets.**

- [ ] **Step 2: Build.** The user runs:

Run: `make -C em-nothreads ColumbaPlaygroundWeb`
Expected: `/em-nothreads/playground-web/` holds `columba.js`, `columba.wasm`, `columba.data`, `runner.html`,
`samples/`.

- [ ] **Step 3: Commit**

```bash
git add examples/Columba/playgroundmain.cpp examples/Columba/playground/runner.html CMakeLists.txt
git commit -m "columba: the playground's web build and its runner frame"
```

(The frame is checked end to end in Task 7.)

### Task 5: `log.js`, from output lines to log entries

**Files:**
- Create: `/examples/Columba/playground/log.js` (ES module, no dependencies)
- Test: `/examples/Columba/playground/log.test.mjs`

**Interfaces:**
- Produces:
  - `export function createLog(limit = 500)`, returning an object with:
    - `push(stream, text)`: takes one frame line (`stream` is `'out'` or `'err'`)
    - `entries()`: array of `{kind: 'print' | 'error' | 'where' | 'stopped' | 'note', text}`, oldest first, at most
      `limit`
    - `bytecode()`: the `@pg:bc` lines joined by `\n`
    - `started()`: whether `@pg:run` was seen
  - The shaping, exact:

| Line in | Entry out |
|---|---|
| out, before `@pg:run`, not `@pg:` | dropped (engine start) |
| out `@pg:bc X` | appended to bytecode, no entry |
| out `@pg:run` | no entry, `started()` true |
| out, after `@pg:run`, not `@pg:` | `print`, text as is |
| err `@pg:error Syntax Error: M at line L, column C, in file: F.` | `error`, `line L: M` |
| err `@pg:error [line L] in script` | `where`, `at line L` |
| err `@pg:error [line L] in N` | `where`, `at line L, in N` |
| err `@pg:error [line ?] in ...` | dropped |
| err `@pg:error StandardSystemImpl...`, `Interpret result...`, `Check VM error messages...` | dropped |
| err `@pg:error X` (anything else) | `error`, `X` |
| err `@pg:stopped` | `stopped`, `The program stopped.` |
| err, `... failed to run, closing` | dropped (the `@pg:` lines said it) |
| err, any other line | dropped |
| an abort (page calls `push('err', '@pg:stopped')` itself) | as `@pg:stopped` |

  - `note` entries are the page's own (Task 6 adds them through `note(text)`, also on this object).

- [ ] **Step 1: Write the failing tests** in `log.test.mjs` (`node:test`, `node:assert`), one per table row, plus:
  - `keeps the last 500 entries`: 600 print lines after `@pg:run` give 500 entries, the first is line 100
  - `a runtime error and where it stopped`: `@pg:error Undefined variable 'y'.`, `@pg:error [line 3] in step`,
    `@pg:error [line 7] in script` give `error`, `where` "at line 3, in step", `where` "at line 7"

- [ ] **Step 2: Run, expect FAIL** (module missing)

Run: `node --test examples/Columba/playground/`

- [ ] **Step 3: Implement `log.js`**

- [ ] **Step 4: Run, expect PASS**

Run: `node --test examples/Columba/playground/`

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/playground/log.js examples/Columba/playground/log.test.mjs
git commit -m "playground: log.js turns the runner's lines into log entries"
```

### Task 6: The editor page

**Files:**
- Create: `/examples/Columba/playground/playground.js` (ES module), `/examples/Columba/playground/playground.css`,
  `/examples/Columba/playground/index.html` (a bare page that mounts it, for local use and the check)
- Test: `/examples/Columba/playground/playground.test.mjs` (the parts that need no browser)

**Interfaces:**
- Consumes: `createLog` (Task 5), the frame messages (Task 4), `samples/*.pg` (Task 3).
- Produces: `export function mountPlayground(root, {base})`, where `base` is the folder URL holding `runner.html`,
  the samples and the build (`'./'` locally, `'/playground/'` on the site). It builds the whole UI inside `root`.
  Pure helpers, exported for tests:
  - `export function lineNumbers(text)`: `"1\n2\n3"` for a three-line text (at least `"1"`)
  - `export function isFrameMessage(event, frame)`: true only when `event.source === frame.contentWindow`
  - `export function canIsolateFrames(navigator)`: true when `navigator.userAgentData?.brands` names Chromium
  - `export const STORAGE_KEY = 'pg-playground-source'`

Layout as the spec draws it: editor left (gutter + `<textarea>`, `spellcheck=false`, Tab inserts four spaces); top
right the frame; bottom right the log; the bytecode in a `<details>` closed by default under the log. Above the
editor: the sample `<select>` (Square, Calculation; opens on Square) and Run. Ctrl+Enter also runs.

Run: the log is cleared; the old frame is removed; a new `<iframe sandbox="allow-scripts" src="{base}runner.html">`
is added; on its `ready` the page posts `{type: 'run', source}`; each `line` goes to `log.push`; `abort` pushes
`@pg:stopped`. While no `@pg:run` came, the log shows the note "Starting...". When `canIsolateFrames(navigator)` is
false, a short note under Run says: "If your script never ends, reload the page: your code is kept."

The text is saved to `localStorage[STORAGE_KEY]` on every input and restored on load (try/catch around both; a
picked sample replaces the text only after a `confirm` when the text differs from every sample).

On a phone width the columns stack (editor, canvas, log), with a 16px side gutter.

- [ ] **Step 1: Write the failing tests** in `playground.test.mjs`:
  - `lineNumbers`: `""` gives `"1"`, `"a\nb"` gives `"1\n2"`
  - `ignores lines from a previous frame`: `isFrameMessage({source: oldWin}, {contentWindow: newWin})` is false
  - `canIsolateFrames`: brands `[{brand: 'Chromium'}]` true, `undefined` userAgentData false

- [ ] **Step 2: Run, expect FAIL**

Run: `node --test examples/Columba/playground/`

- [ ] **Step 3: Implement `playground.js`, `playground.css`, `index.html`**

- [ ] **Step 4: Run, expect PASS**

Run: `node --test examples/Columba/playground/`

- [ ] **Step 5: Commit**

```bash
git add examples/Columba/playground/playground.js examples/Columba/playground/playground.css examples/Columba/playground/index.html examples/Columba/playground/playground.test.mjs
git commit -m "playground: the editor page, editor, canvas frame, log and tucked away bytecode"
```

### Task 7: The headless check, the start time, and the site page

**Files:**
- Create: `/examples/Columba/playground/check.mjs` (model: `/examples/Columba/web/check.mjs`)
- In `/home/corse/Documents/AstroTest` (its own repo, branch `main`):
  - Create: `/src/pages/playground.astro` (site `Layout`, a root `<div>`, `playground.css`, and
    `mountPlayground(root, {base: '/playground/'})`)
  - Modify: `/src/components/Header.astro` (a "Playground" link after Demos)
  - Modify: `/public/_headers` (a `/playground/*` rule: `Access-Control-Allow-Origin: *`, so the opaque-origin frame
    may fetch `columba.wasm` and `columba.data`)
  - Copy: `/em-nothreads/playground-web/*` into `/public/playground/`

**Interfaces:**
- Consumes: everything above.
- Produces: `node examples/Columba/playground/check.mjs <playground-web folder>`. It serves the folder with
  `Access-Control-Allow-Origin: *`, opens `index.html` in headless Chrome, prints one `ok` / `FAIL` line per check, and
  exits 0 when all are ok:
  - `square sample draws in the sandboxed frame`: Run; within 10 s the log has the sample's print; a canvas pixel
    away from the corner is not the clear colour
  - `calculation sample prints`: pick Calculation, Run, the expected lines are in the log in order
  - `a syntax error names its line`: source `var x = ;` on line 2, the log has `line 2:` and "The program stopped."
  - `a handler error stops the program`: an `onDelta` with `1 + none`, exactly one `error` entry after 2 s, and
    "The program stopped."
  - `the bytecode panel is closed and filled`: `<details>` not open, its text names `<script>`
  - `an endless loop does not take the page`: source `while (true) {}`, Run; within 2 s the page still answers
    `page.evaluate`, and a second Run of the square sample prints. Prints `SKIP` (not `FAIL`) with a reason when the
    browser runs the frame on the page's thread, so the author learns what headless Chrome does
  - `start time`: the median of 5 Runs of the square sample from click to `@pg:run`, printed in ms, `FAIL` above
    3000

- [ ] **Step 1: Write `check.mjs`**

- [ ] **Step 2: Run it**

Run (from a folder with playwright-core installed):
`node /home/corse/Documents/PgEngine/examples/Columba/playground/check.mjs /home/corse/Documents/PgEngine/em-nothreads/playground-web`
Expected: every line `ok` (or `SKIP` for the endless loop, with its reason). If the start time fails, stop and report
the numbers to the user before anything else.

- [ ] **Step 3: Commit the check** (PgEngine)

```bash
git add examples/Columba/playground/check.mjs
git commit -m "playground: the headless check, with the start time per run"
```

- [ ] **Step 4: Add the site page, the nav link, the header rule, and copy the build** (AstroTest)

- [ ] **Step 5: Build the site and look at it**

Run: `cd /home/corse/Documents/AstroTest && npm run build && npm run preview`, then open `/playground` with playwright:
the square draws, the log shows its print, the page sits in the site's layout at desktop and phone width.

- [ ] **Step 6: Commit in AstroTest, do not push** (pushing deploys the site: the user does it)

```bash
git add src/pages/playground.astro src/components/Header.astro public/_headers public/playground
git commit -m "playground: write and run PgScript in the browser"
```
