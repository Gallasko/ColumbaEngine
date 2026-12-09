# Writer story step Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `article story <id>` finds sourced story bits and questions for an idea and writes `story.md` for the author to write their story in; a transcript archive keeps the sessions it digs; the plan and the drafts build on the author's story.

**Architecture:** Three new PgScript files in `tools/writer/lib/`: `transcripts.pg` (the archive: digest, index, forget, cited-by), `story.pg` (story.md written and read back, pure), `steps_story.pg` (the command: sources, Claude call, checks). `plan` and `draft` read story.md through `story.pg`. The Writer app's model gets the new idea field and actions; its ideas view edits story.md.

**Tech Stack:** PgScript (run by `/release/PgCompilerBootstrap`), the tool's test harness (`tools/writer/test/run.pg`, fake claude), C++ / GoogleTest for the Writer app's model (`test_writer`).

**Spec:** `/docs/superpowers/specs/2026-12-09-writer-story-step-design.md` (read it first; this plan argues from it).

## Global Constraints

- Tooling stays in PgScript: no Python anywhere. External programs through `os.call` are fine where the tool already uses them (`git`) plus `stat` and `grep`.
- The author runs builds and test suites themself: give the command as a `!`-prefixed line and wait for the output; never run `make` (and never `-j`) yourself.
- Code comments are ASCII only: no em dashes, arrows or multiplication signs.
- Commit messages in the repo's style (`Writer: ...`), with **no** `Co-Authored-By` line.
- Commit only the files the task touched (`git commit -- <paths>`); parallel sessions share the tree, never `git stash`, never `git add -A`.
- The archive is never inside a repository: default `/home/corse/Documents/Transcripts`.
- The tool never deletes a digest by itself and never writes a forgotten session again.
- A bit with a source that does not check out is dropped, never written.
- `article plan` keeps working on an idea with no story.md.
- The author's sections of story.md ("The story", each "Answer:") are never changed by the tool.

## Review Focus

1. A transcript line that is not valid JSON (a session being written while the digest runs, its last line cut): skipped, the rest digested. Test in Task 1.
2. A `.jsonl` that grows after its digest (an ongoing session): digested again on the next update, unless forgotten. Test in Task 1.
3. A story.md the author edited by hand in odd ways (no "## Questions" heading, an "Answer:" left empty, bits deleted): `parseStory` still returns the story, never fails, and `--again` keeps the story verbatim. Test in Task 2.
4. An idea whose `sources` is empty and whose commits are only in `notes` (ideas 34-37 today): the commit log still reaches the prompt. Test in Task 3.
5. A plan.md written before this change (no `story:` lines): parses, and `plan --again` writes `story:` lines. Test in Task 4.

---

### Task 1: The transcript archive

**Files:**
- Create: `/tools/writer/lib/transcripts.pg`
- Modify: `/tools/writer/article.pg` (import, usage line, dispatch of `transcripts`)
- Modify: `/tools/writer/defaults/config.json` (keys `sessions`, `transcripts`, `devlog`, model `story`)
- Modify: `/tools/writer/test/harness.pg` (`tempSite` sets `sessions`, `transcripts`, `devlog` to folders inside the temp site, created)
- Create: `/tools/writer/test/t_transcripts.pg`, add it to `/tools/writer/test/run.pg` as group `transcripts`
- Create: `/tools/writer/test/sessions/a.jsonl` (fixture)

**Interfaces:**
- Produces:
  - `fun archiveDir(config)`: `config.transcripts`, or `none` when unset
  - `fun digestSession(path)`: `{text, first, last, branch, opening}`; `text` is `""` when the session has no message
  - `fun updateArchive(config)`: `{digested, unchanged, forgotten, ms}` (counts and milliseconds); prints one line with them
  - `fun citedBy(config)`: table session id to list of slugs whose `story.md` holds `transcript <id>`
  - `fun commandTranscripts(config, args)`: `[]` lists, `["--update"]` updates, `["forget", id...]` forgets
- Config keys (defaults): `"sessions": "/home/corse/.claude/projects/-home-corse-Documents-PgEngine"`, `"transcripts": "/home/corse/Documents/Transcripts"`, `"devlog": "/home/corse/Documents/Devlog"`, `"models".story: "opus"`.

Digest format (`<archive>/<session-id>.md`):

```
# Session <id>
first: <ts>  last: <ts>  branch: <gitBranch>

## <ts> user
<text>

## <ts> assistant
<text>
```

`index.json`: `{sessions: {<id>: {size, mtime, first, last, opening, forgotten}}}`. Size and mtime from `os.call(["stat", "-c", "%s %Y", path])`.

Reading a session: `os.call(["grep", "-F", "-e", "\"type\":\"user\"", "-e", "\"type\":\"assistant\"", path])`, then line by line. Skip before parsing: lines holding `"tool_use_id"`, `"isMeta":true`, and assistant lines without `"type":"text"`. A line `json.parse` rejects is skipped. User text is `message.content` when a string, else the `text` blocks joined; assistant text is its `text` blocks (never `thinking`, never `tool_use`). A user text starting with `<command-` or `<local-command` is skipped.

- [ ] **Step 1: Write the fixture and the failing tests**

`test/sessions/a.jsonl`, one object a line: a `queue-operation`; a user line with string content `"Start the editor"` (timestamp `2026-11-16T11:00:00Z`, `gitBranch` `dev`, `sessionId` `a`); an assistant line with blocks `thinking` + `text "Let us draw a glyph"`; a user line with a `tool_result` block (holds `tool_use_id`); an assistant line with only `tool_use`; a user line with content `"<command-name>/clear</command-name>"`; a last line cut in the middle (`{"type":"user","mess`).

`t_transcripts.pg`, group `transcripts`, each check by name:
- `digest keeps two texts`: `digestSession(fixture).text` contains `"Start the editor"` and `"Let us draw a glyph"`, and `countOf(text, "\n## ") == 2`.
- `digest drops tool output and thinking`: text does not contain `tool_use_id`, the thinking text, or `/clear`.
- `digest header`: text starts with `"# Session a\nfirst: 2026-11-16T11:00:00Z"` and holds `branch: dev`.
- `update digests a new session`: copy the fixture into the site's sessions folder as `a.jsonl`; `article transcripts --update` exits 0; `<archive>/a.md` exists; index has `a`.
- `update leaves an unchanged session`: run again; output says `0 digested, 1 unchanged`.
- `a grown session is digested again`: append a user line `"Second message"`; update; `a.md` contains `"Second message"`.
- `a deleted jsonl leaves its digest`: delete `a.jsonl`; update; `a.md` still exists.
- `forget deletes and marks`: copy the fixture back as `b.jsonl` (sessionId b), update, `article transcripts forget b` exits 0; `b.md` gone; index `b.forgotten == true`; append to `b.jsonl`, update: `b.md` still absent.
- `a digest deleted by hand counts as forgotten`: delete `a.md` by hand, copy the fixture as `a.jsonl` again, update: `a.md` absent; index `a.forgotten == true`.
- `list shows cited by`: write `<site>/writer/articles/some-slug/story.md` holding `(transcript c 2026-11-16T11:00:00Z)`; digest a session `c`; `article transcripts` output has the line for `c` containing `cited by: some-slug`.
- `no archive configured`: a site whose config has no `transcripts`: `article transcripts --update` exits 0 and prints `no transcript archive`.

- [ ] **Step 2: Run them, see them fail**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg transcripts`
Expected: FAIL lines (the command and functions do not exist).

- [ ] **Step 3: Implement `lib/transcripts.pg`, the config keys, the dispatch**

`updateArchive` creates the archive folder when missing; a session id is the `.jsonl`'s file name without the extension; an index entry with `forgotten` true or whose digest file is gone (while its entry exists) is marked forgotten and skipped. `commandTranscripts` list: a line a session not forgotten, `<id> <first date> <last date> <KB> <opening>` and `  cited by: <slugs>` when any, newest first.

- [ ] **Step 4: Run them, see them pass**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg transcripts`
Expected: no FAIL line, the pass count printed.

- [ ] **Step 5: Measure on the real sessions**

Run: `! cd /home/corse/Documents/PgEngine && time release/PgCompilerBootstrap tools/writer/article.pg transcripts --update`
Expected: every session digested, the archive at `/home/corse/Documents/Transcripts`. Report the time and the archive's size (`du -sh`) to the author. If it takes more than about 5 minutes, stop and report before going on (the spec allows streaming changes, the author decides).

- [ ] **Step 6: Commit**

```bash
git commit -m "Writer: a transcript archive the author prunes (transcripts, --update, forget)" -- tools/writer/lib/transcripts.pg tools/writer/article.pg tools/writer/defaults/config.json tools/writer/test/harness.pg tools/writer/test/t_transcripts.pg tools/writer/test/run.pg tools/writer/test/sessions/a.jsonl
```

---

### Task 2: story.md written and read back

**Files:**
- Create: `/tools/writer/lib/story.pg`
- Create: `/tools/writer/test/t_story.pg` (group `story`; this task's checks are pure, no tool run), add to `run.pg`

**Interfaces:**
- Produces:
  - `fun storyFile(config, slug)`: `articleDir(config, slug) + "/story.md"`
  - `fun storyText(title, story, questions, bits)`: the file's text. `questions` is a list of `{question, answer}`, `bits` a list of `{when, kind, what, quote, source}` (`quote` may be `""`).
  - `fun parseStory(text)`: `{story, questions, bitsText}`; `story` is the trimmed text under `## The story`, `questions` the list of `{question, answer}` under `## Questions`, `bitsText` everything under `## Bits` as written. Never fails: a missing section is `""` or `[]`.
  - `fun mergeQuestions(old, fresh)`: the fresh questions in their order, each with the old answer of the same question text (trimmed compare); then every old question with a non-empty answer that is not among the fresh ones.
  - `fun answeredText(questions)`: `"Q: ...\nA: ..."` pairs, answered ones only, `"(none)"` when there are none.

Format exactly as the spec's "story.md" section: the `# Story: <title>` line, the comment, `## The story`, `## Questions` (numbered, `   Answer:` line under each, the answer after it on the same line or the lines below until the next number), `## Bits` (one `- **<when> · <kind>** <what> *"<quote>"* (<source>)` a bit, the quote part only when non-empty).

- [ ] **Step 1: Write the failing tests**

- `round trip`: `parseStory(storyText("T", "My story.\n\nTwo paragraphs.", [{question: "Why?", answer: "Because."}, {question: "When?", answer: ""}], [bit]))` gives `story == "My story.\n\nTwo paragraphs."`, two questions, the first answer `"Because."`, the second `""`, and `bitsText` holding the bit's source.
- `a multi-line answer`: an answer of two lines comes back with both.
- `no questions heading`: a text with only `# Story: T` and `## The story\nabc`: `story == "abc"`, `questions == []`, `bitsText == ""`.
- `bits deleted by hand`: no `## Bits` section: parses, `bitsText == ""`.
- `merge keeps answers`: `mergeQuestions([{question: "Why?", answer: "A"}, {question: "Old?", answer: "B"}, {question: "Empty?", answer: ""}], [{question: "New?", answer: ""}, {question: "Why?", answer: ""}])` is `[New? "", Why? "A", Old? "B"]` in that order (Empty? dropped).
- `answered text`: `answeredText` of the above holds `"Q: Why?\nA: A"` and not `"Empty?"`; of `[]` is `"(none)"`.

- [ ] **Step 2: Run them, see them fail**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg story`
Expected: FAIL (functions undefined).

- [ ] **Step 3: Implement `lib/story.pg`**

- [ ] **Step 4: Run them, see them pass**

Same command. Expected: no FAIL line.

- [ ] **Step 5: Commit**

```bash
git commit -m "Writer: story.md written and read back" -- tools/writer/lib/story.pg tools/writer/test/t_story.pg tools/writer/test/run.pg
```

---

### Task 3: `article story <id>`

**Files:**
- Create: `/tools/writer/lib/steps_story.pg`
- Create: `/tools/writer/prompts/story.md`
- Create: `/tools/writer/test/replies/story.json`
- Modify: `/tools/writer/lib/history.pg` (`isTracked` and `trackedFiles` know `story.md`)
- Modify: `/tools/writer/article.pg` (import, usage line, dispatch `story <id> [--again] ["direction"]`)
- Modify: `/tools/writer/test/t_story.pg` (tool-run checks)

**Interfaces:**
- Consumes: `updateArchive(config)`, `archiveDir(config)` (Task 1); `storyFile`, `storyText`, `parseStory`, `mergeQuestions` (Task 2); `slugForIdea(config, idea)` (`steps_plan.pg`); `loadIdeas`, `saveIdeas`, `ideaArg` (`ideas.pg`); `askClaude`, `prompt`, `fill`, `modelFor` (`claude.pg`); `recordStep(config, slug, kind, by, fields, rels)`, `noteOutside(config, slug)` (`history.pg`).
- Produces:
  - `fun storySchema()`: `{bits: [{when, kind, what, quote, source}], questions: [string]}`, `kind` one of `decision`, `dead end`, `measure`, `bug`, `surprise`, `words`; `allowEmpty: ["bits", "questions"]` is not set (both must hold something)
  - `fun commitRefs(text)`: the hashes (7 to 40 hex chars, word-bounded) and ranges `<hex>..<hex>` in `text`, in order, no duplicates
  - `fun commitLog(engine, refs)`: `git -C <engine> log --stat --format=...` output for each ref (a range as is, a hash with `-1`), joined; `"(none)"` when `refs` is empty
  - `fun sourceExists(config, source)`: true when the source is `transcript <id> ...` with `<archive>/<id>.md` existing; or holds a commit hash `git cat-file -e` accepts in the engine; or starts with a path (absolute, or relative to the engine, the devlog, the notes) to an existing file, anything after the path (`:123`, `#heading`, ` (line 4)`) ignored
  - `fun commandStory(config, idText, again, direction)`
  - idea fields: `idea.slug` set, `idea.story = true`

Prompt values (`prompts/story.md`): `title`, `question`, `why`, `ideaNotes`, `sources`, `commits` (`commitLog` of `commitRefs(sources + notes)`), `direction` (or `"(none)"`), and the five source folders (`engine`, `notes`, `devlog`, `transcripts`, `specs` = `<engine>/docs/superpowers`), each `"(not available)"` when missing. The prompt asks for at most about 25 bits in date order that change how the story is told, 3 to 6 questions about what happened without a written reason, quotes verbatim, a source on every bit, and says how to grep the archive (by commit hash, file name, the idea's words) instead of reading it whole. Claude's tools: `"Read,Grep,Glob"`; dirs: every available folder above.

Order inside `commandStory`: check the status (`new` becomes `accepted`; `accepted`, `planned` go on; others `fail`); `slugForIdea`; story.md exists and not `again`: print where it is and `return`; `updateArchive`; a missing source prints `skipped <name>: <path> not found`; ask Claude; drop bits whose `sourceExists` is false and print `dropped N bits with no source found`; when again, keep `parseStory(old).story` and `mergeQuestions(old.questions, fresh)`; when a record exists, `noteOutside(config, slug)` before writing; write; `recordStep(config, slug, "story", "claude", {idea, model, again, bits, dropped}, ["story.md"])`; save the idea; print `wrote <path>` and `next: write your story in story.md, then \`article plan <id>\``.

- [ ] **Step 1: Write the failing tests**

`replies/story.json`: three bits, with sources `a.txt` (exists in the test engine: kept), `transcript zz 2026-11-16T11:00:00Z` (no digest: dropped) and `nothere.md` (dropped). Two questions.

Checks (in `t_story.pg`, using `ideasSite()`):
- `story on a new idea`: `ideas`, then `story 1` exits 0; `<site>/writer/articles/<PLANNED_SLUG>/story.md` exists; the idea is `accepted` with `slug == PLANNED_SLUG` and `story == true`; no `record.json` in the folder.
- `bits checked`: story.md holds the `a.txt` bit and not `nothere.md` nor `transcript zz`; output contains `dropped 2 bits`.
- `story twice says it exists`: `story 1` again exits 0, output contains `exists`, file unchanged.
- `--again keeps the author's story and answers`: write `"I first tried one string."` under `## The story` and `Because.` as the first question's answer; `story 1 --again` exits 0; `parseStory` of the file has that story and that answer.
- `history has the step`: the article's `history.jsonl` has an event with `kind == "story"`; `.history/story.md` exists.
- `commits from the notes reach the prompt`: an idea added with `idea "Mine" "<first commit hash of the test engine>"` (`git -C engine rev-parse HEAD~1`); `story 1` with `FAKE_CLAUDE_LOG`; the log contains `Tables: int keys are ints`.
- `commitRefs`: `commitRefs("see d694ddac..8f76b25f and 3552e2d8, not deadbeefx")` is `["d694ddac..8f76b25f", "3552e2d8"]`.
- `story on a planned idea`: `plan 1` then (on a fresh site) `story 1` after `plan 1`: exits 0, story.md in the existing folder, status stays `planned`.
- `story on a declined idea fails`: exit code 1.
- `a missing devlog is skipped`: the config's `devlog` points at a missing folder: exits 0, output contains `skipped devlog`.

- [ ] **Step 2: Run them, see them fail**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg story`
Expected: FAIL lines for the tool-run checks.

- [ ] **Step 3: Implement `steps_story.pg`, `prompts/story.md`, the history change, the dispatch**

- [ ] **Step 4: Run the story and history groups, see them pass**

Run: `! cd /home/corse/Documents/PgEngine && for g in story history steps; do release/PgCompilerBootstrap tools/writer/test/run.pg $g; done`
Expected: no FAIL line in any (`history` and `steps` hold the history checks).

- [ ] **Step 5: Commit**

```bash
git commit -m "Writer: article story, the bits and questions for the author's story" -- tools/writer/lib/steps_story.pg tools/writer/prompts/story.md tools/writer/test/replies/story.json tools/writer/lib/history.pg tools/writer/article.pg tools/writer/test/t_story.pg
```

---

### Task 4: The plan reads the story

**Files:**
- Modify: `/tools/writer/lib/plan.pg` (`CHAPTER_KEYS` gets `"story"` last; the format comment)
- Modify: `/tools/writer/lib/steps_plan.pg` (`planSchema` chapter gets `story`, required; `commandPlan` reads story.md; the chapter copy keeps `story`)
- Modify: `/tools/writer/prompts/plan.md`
- Modify: `/tools/writer/test/replies/plan.json` (each chapter gets a `story` value; the second one `"none"`)
- Modify: `/tools/writer/test/t_plan.pg`

**Interfaces:**
- Consumes: `storyFile`, `parseStory`, `answeredText` (Task 2).
- Produces: a chapter field `story` (string, `""` when absent) in every parsed plan; prompt values `story`, `answers`, `bits` in `prompts/plan.md`.

Prompt text to add (in the prompt's own style): the author's story, their answers and the bits, each under its own heading; then: the story is the author's, told as they tell it; the chapters may follow its order; a bit is a sourced fact and may go into `facts` with its source; nothing in the story or bits is changed or added to; each chapter's `story:` says which part of the author's story it tells, in a few words, or `none`.

- [ ] **Step 1: Write the failing tests** (in `t_plan.pg`)

- `the story reaches the plan prompt`: on an ideas site, write `story.md` for idea 1 by running `story 1`, put `"I first tried one string."` under `## The story` and an answer; `plan 1` with `FAKE_CLAUDE_LOG`: the log contains `I first tried one string.` and the answer.
- `an empty story says so`: `story 1` then `plan 1` without writing a story: output contains `has no story written`.
- `no story.md: plan as before`: `plan 1` on a site without story: the log contains `(none)` for the story and exits 0.
- `story lines in the plan`: the written plan.md has `story: ` under each chapter; `parsePlan` gives chapter 1's `story` from the reply.
- `an old plan without story lines parses`: `parsePlan` of `samplePlan()`'s text with the `story:` lines removed is `ok` and chapter 1's `story == ""`.

- [ ] **Step 2: Run them, see them fail**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg plan`
Expected: FAIL lines for the new checks.

- [ ] **Step 3: Implement**

- [ ] **Step 4: Run plan, state and draft groups, see them pass**

Run: `! cd /home/corse/Documents/PgEngine && for g in plan core draft; do release/PgCompilerBootstrap tools/writer/test/run.pg $g; done`
Expected: no FAIL line (the extra chapter key must not break state or drafts).

- [ ] **Step 5: Commit**

```bash
git commit -m "Writer: the plan reads the author's story, a story line a chapter" -- tools/writer/lib/plan.pg tools/writer/lib/steps_plan.pg tools/writer/prompts/plan.md tools/writer/test/replies/plan.json tools/writer/test/t_plan.pg
```

---

### Task 5: The drafts tell the author's story

**Files:**
- Modify: `/tools/writer/lib/steps_draft.pg` (`commandDraft` values)
- Modify: `/tools/writer/prompts/draft.md`
- Modify: `/tools/writer/defaults/voices.md` and `/home/corse/Documents/AstroTest/writer/voices.md` (the `story` voice; the site copy is the author's file, edit only that section)
- Modify: `/tools/writer/test/t_draft.pg`

**Interfaces:**
- Consumes: `storyFile`, `parseStory`, `answeredText` (Task 2); `chapter.story` (Task 4).
- Produces: draft prompt values `story` (the author's story or `"(none)"`), `answers`, `chapterStory` (`chapter.story` or `"none"`).

Prompt text to add: this chapter tells `{{chapterStory}}` of the author's story; tell it as the author told it, keep their quotes word for word, add no event; when the story is `(none)`, tell no path (no "first I tried"), only how it works.

New `story` voice text (both copies): "First person, from the author's story only: what they tried, what broke, what the numbers said, in their words. With no story, tell no path: say how it works. The explanation comes through the story, never instead of it."

- [ ] **Step 1: Write the failing tests** (in `t_draft.pg`)

- `the story reaches the draft prompt`: a planned article whose folder has a story.md with story `"I first tried one string."`; `draft <slug> 1` with `FAKE_CLAUDE_LOG`: every `=== call draft` block contains it.
- `no story: none said`: without story.md the draft prompt contains `(none)` after the story heading.
- `the chapter's story line`: a plan whose chapter 1 has `story: the 11-18 rewrite`: the prompt contains `the 11-18 rewrite`.

- [ ] **Step 2: Run them, see them fail**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg draft`
Expected: FAIL lines for the new checks.

- [ ] **Step 3: Implement, and edit both voices.md copies**

- [ ] **Step 4: Run them, see them pass**

Same command. Expected: no FAIL line.

- [ ] **Step 5: Commit** (the site's voices.md is in the AstroTest repo: commit it there separately with the same message)

```bash
git commit -m "Writer: the drafts tell the author's story, the story voice invents no path" -- tools/writer/lib/steps_draft.pg tools/writer/prompts/draft.md tools/writer/defaults/voices.md tools/writer/test/t_draft.pg
git -C /home/corse/Documents/AstroTest commit -m "Writer: the story voice invents no path" -- writer/voices.md
```

---

### Task 6: The Writer app

**Files:**
- Modify: `/examples/Writer/model/state.h` (`Idea` gets `bool story = false;`), `/examples/Writer/model/state.cpp` (`parseIdeas` reads `story`, a bool, false when absent)
- Modify: `/examples/Writer/model/home.h`, `/examples/Writer/model/home.cpp` (`ideaActions`; new `storyPath`)
- Modify: `/examples/Writer/ui/ideasview.cpp`, `/examples/Writer/ui/writerview.h` (the panel edits story.md)
- Modify: `/test/writer/home.cc`, `/test/writer/state.cc`

**Interfaces:**
- Consumes: the `story` command (Task 3), `edited <slug> story.md` (Task 3 made it tracked).
- Produces: `std::string storyPath(const std::string& writerDir, const std::string& slug)` in `home.h` (`writerDir + "/articles/" + slug + "/story.md"`).

Actions (replacing the comment in `home.h`):
- accepted, no story: `Story` `{"story", id}`, `Plan`, `Decline`
- accepted, story: `Story again` `{"story", id, "--again"}`, `Plan`, `Decline`
- planned: `Open` (with a slug), `Plan again`, then `Story` or `Story again`
- others unchanged.

Panel: reading an idea with `story` and a slug, the lower field shows story.md (read with `readFile(storyPath(...))`), labelled `Your story (story.md: write under "The story", answer the questions)`, always editable; Ctrl+S or the Save button writes it with `writeFile` and then runs `{"edited", slug, "story.md"}`. Otherwise the field is the notes, as today. After a `story` command finishes, the panel reloads story.md when it is not dirty.

- [ ] **Step 1: Write the failing tests**

In `home.cc`, `IdeaActionsPerStatus` updated to the new lists, plus `IdeaActionsWithStory`: an accepted idea with `story = true` gives `{"Story again", "Plan", "Decline"}` and the first's args `{"story", "5", "--again"}`; a planned one with a slug and a story gives `{"Open", "Plan again", "Story again"}`. `StoryPath`: `storyPath("/w", "a-b") == "/w/articles/a-b/story.md"`.
In `state.cc`: `parseIdeas` of an idea with `"story": true` has `story == true`; without the key, `false`.

- [ ] **Step 2: Build and run, see them fail**

Run: `! cd /home/corse/Documents/PgEngine/release && make test_writer && ./test_writer`
Expected: compile errors or FAILED tests on the new expectations.

- [ ] **Step 3: Implement the model, then the panel**

- [ ] **Step 4: Build and run, see them pass; build the app**

Run: `! cd /home/corse/Documents/PgEngine/release && make test_writer && ./test_writer && make Writer`
Expected: all tests pass, Writer builds. Then ask the author to open the Writer, run Story on an accepted idea, edit and save story.md.

- [ ] **Step 5: Commit**

```bash
git commit -m "Writer app: Story in the ideas view, story.md edited in the idea's panel" -- examples/Writer/model/state.h examples/Writer/model/state.cpp examples/Writer/model/home.h examples/Writer/model/home.cpp examples/Writer/ui/ideasview.cpp examples/Writer/ui/writerview.h test/writer/home.cc test/writer/state.cc
```

---

### Task 7: README, and the whole suite

**Files:**
- Modify: `/tools/writer/README.md` (the steps list: `story` between `accept` and `plan`; a short "Story" section: what story.md holds, which sections are the author's, `--again`; a "Transcript archive" section: where, `transcripts`, `--update`, `forget`, nothing pruned, the 30-day deletion by Claude Code; the config table: `sessions`, `transcripts`, `devlog`)

- [ ] **Step 1: Write the README sections**

- [ ] **Step 2: Run the whole tool suite**

Run: `! cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg`
Expected: no FAIL line.

- [ ] **Step 3: Commit**

```bash
git commit -m "Writer README: the story step and the transcript archive" -- tools/writer/README.md
```
