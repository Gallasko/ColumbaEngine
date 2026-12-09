# Writer: the story step

Date: 2026-12-09. Status: design, approach chosen by the author.

## Why

A reader on Reddit called part 1 of the text editor article "typical LLM content". Part of that was
fair: every chapter has the same shape, every point gets the same weight, and the article explains
the final state smoothly, as if nothing was ever tried and dropped. What a model cannot invent is
the author's path: what was tried first, what was measured, what broke, what changed, and why.

That path already exists in writing: the Devlog vault, the Claude session transcripts, the specs and
plans, the memory notes, the commits. Nobody digs it out before planning today, so the plan and the
drafts never see it.

The story step digs it out. The tool finds **story bits** (each a moment, with its date and its
source) and asks the author a few questions; **the author writes the story**, in their own words.
The plan and the drafts then build on that story. Automating the story itself (Claude drafting it
from the bits) comes later, once the bit-finding prompt has been tuned on real articles.

The guide got the matching rules the same day (`guide.md`, "Weight and shape": depth follows what is
surprising, the author's path is part of the explanation and never invented, no recap).

## Goals

- `article story <id>` for an accepted idea: Claude reads the idea's sources and everything they
  lead to in the five story sources, and the tool writes `story.md` with the bits, the questions and
  an empty section for the author's story.
- `article plan <id>` reads the author's story when there is one, and the plan says which part of
  it each chapter tells.
- The drafts see the author's story, so they can tell it.
- The bit-finding prompt is its own file (`prompts/story.md`), easy to tune.
- The Writer app can run the step from the ideas view.

## Non-goals

- Claude writing the story. Not in this version.
- `article story <slug>`: the step is keyed by the idea id only (a planned idea is fine).
- One story shared by a series: each part's idea has its own story (my call), even when parts 3-5
  dig the same sessions.
- A hook that fills the archive at the end of every session. `article transcripts --update` is run
  by hand and by `article story`; a hook can come later.
- Changing Claude Code's `cleanupPeriodDays`: the author's setting, not the tool's.
- Searching other projects' transcripts (AstroTest and others): only the PgEngine project's.

## Anti-goals (a failure even if it works)

- A bit that did not happen. Every bit names a source the author can open; a bit with no source is
  dropped by the tool. Paraphrase is fine, a quote must be verbatim.
- The author's story rewritten, smoothed or "improved" by the plan or the drafts. They tell it; they
  do not change what happened. Quotes in the author's story stay as written.
- The story step made mandatory. `article plan` still works on an idea without a story.

## Approaches considered

1. **`article story <id>`, before the plan (chosen by the author).** Fixes the slug early, writes
   `story.md` in the article folder; the plan reads it, so the chapter order can follow the story.
   Cost: the ideas view and the history learn about a folder that has a story but no plan yet.
2. `article story <slug>`, after the plan, before the drafts. Fits the per-article machinery as it
   is, but the chapters are decided before the story is known: the story can only colour them.
3. Bits gathered by `article ideas` for every idea it proposes. No new command, but it digs
   transcripts for up to six ideas a run, declined ones included: costly and mostly wasted.

## The design

### The command

`article story <id> [--again] ["a direction"]`

- The idea may be `new` (it becomes `accepted`), `accepted` or `planned` (my call: so an article
  already planned, like the text editor's parts 1 and 2, can get a story; its folder and record
  exist, and `plan <id> --again` then reads the story into `plan-new.md`). `written` and `declined`
  fail.
- The slug is fixed here: `slugForIdea` as `plan` does, then `idea.slug` is saved in `ideas.json`.
  The status stays `accepted`; `idea.story` becomes `true`. `plan` then reuses the slug unchanged
  (it already returns `idea.slug` when set).
- The folder `writer/articles/<slug>/` is created. No `record.json` yet: the record is still born
  with the plan, so `article articles --json` and `state` are unchanged (they list folders with a
  record only).
- `story.md` exists and `--again` is not given: print where it is and stop, as `plan` does.
  `--again`: the bits and questions are found again; the author's section is kept exactly as it is
  (only the generated sections are replaced). This differs from `plan --again` (which writes a
  `-new` file beside) on purpose: the author's text lives in the same file, and the generated part is
  not theirs to lose.
- The direction (optional) steers the search: "the timings", "why not a rope".

### The sources Claude reads

Five, all read-only, all passed as directories to `askClaude` (tools `Read,Grep,Glob`):

| Source | Where | Config key |
|---|---|---|
| Memory notes | `~/.claude/projects/-home-corse-Documents-PgEngine/memory` | `notes` (exists) |
| Devlog vault | `~/Documents/Devlog` (`Days/`, `Topics/`, `Open points.md`) | `devlog` (new) |
| Transcripts | a text digest of `~/.claude/projects/-home-corse-Documents-PgEngine/*.jsonl` (below) | `transcripts` (new) |
| Specs and plans | `<engine>/docs/superpowers/specs`, `.../plans` | inside `engine` |
| Commits and code | `<engine>` (git log through the commits listed in the idea's sources) | `engine` |

Claude gets no shell (my call). The tool finds the commit hashes and ranges written in the idea's
`sources` **and** `notes` (ideas 34-37 have empty `sources` and their ranges in `notes`), runs
`git log --stat` on them itself and puts the output in the prompt. A bit whose source is a commit is
checked with `git cat-file -e`.

A missing source (key absent, folder missing) is skipped with a line printed, never fatal: the
defaults hold the author's paths, like `notes` does today.

### The transcript archive

The raw transcripts are 67 files, 1.9 GB, one JSON object a line, most of it tool output; a single
line can be hundreds of KB. Grepping them as they are floods Claude's context. And Claude Code
deletes them after 30 days (no `cleanupPeriodDays` is set): the oldest left is from 2026-11-16, the
October sessions are gone, the text editor's go from about 2026-12-16.

So the tool keeps an **archive** (the author's decision): a digest a session, kept after its
`.jsonl` is gone, until the author deletes it. Each digest is `<archive>/<session-id>.md`, holding
only:

- each user message's text, with its timestamp;
- each assistant message's text (not thinking, not tool calls, not tool results), with its timestamp;
- the session's first timestamp and git branch at the top.

Where: `/home/corse/Documents/Transcripts` (config key `transcripts`), outside every repository.
It is every word of every session, and the site's `writer/` is pushed to deploy: the archive is
never inside it (my call on the place).

`<archive>/index.json` keeps, a session: the `.jsonl`'s size and modification time when last
digested, its first and last timestamp, its first user message (cut to a line), and `forgotten`
(true once the author deleted it).

Commands:

- `article transcripts` lists the archive: a session a line, its dates, its size, its first user
  message, and which articles' `story.md` cite it ("cited by: a-text-editor-...-part-3"), so the
  author can see what is used and what is not.
- `article transcripts --update` digests every session whose `.jsonl` is new or changed since its
  digest; nothing else. `article story` runs it first. Run it once as soon as it is built, so the
  November sessions are in before they go.
- `article transcripts forget <session-id>...` deletes those digests and marks them `forgotten`.
  A digest deleted by hand (file gone, index entry there) counts as forgotten too.
- A forgotten session is never digested again, even while its `.jsonl` exists or grows. A `.jsonl`
  deleted by Claude Code changes nothing in the archive: nothing is ever pruned by the tool.

Claude greps the archive folder, finds a session and a time, and quotes from it with the session id
and timestamp as the source.

The digest is written in PgScript (the tooling rule). The first run reads 1.9 GB: the builder
measures it; if it is too slow, it streams line by line and skips a line early on its `"type"`
(`queue-operation`, `attachment`, tool results) before parsing it. Its cost is reported in the
step's output.

### What Claude answers (schema)

```
{
  bits: [ { when: "2026-11-18", kind: "decision" | "dead end" | "measure" | "bug" | "surprise"
            | "words", what: "...", quote: "..." (optional, verbatim), source: "..." } ],
  questions: [ "..." ]
}
```

- `source` is something the author can open: a file path (with a line or a heading), a commit hash,
  or `transcript <session-id> <timestamp>`. The tool drops a bit whose source names a file that does
  not exist, or a transcript session that has no digest, and prints how many it dropped.
- `words` is a bit that is the author's own words at the time (a decision said in a session, a
  frustration), quote required.
- Bits come in date order. At most about 25; the prompt asks for the ones that change how the story
  is told, not every commit.
- `questions`: 3 to 6, each about something the sources show happened but not why, or a choice
  whose reason is not written anywhere ("The devlog says you dropped the gap buffer on 11-18. What
  made you drop it?").

### story.md

```markdown
# Story: <idea title>

<!-- Written by `article story`. Write your story under "The story": the plan and the drafts read
that section and your answers, and the bits as sourced facts. `article story <id> --again` finds the
bits again and keeps your sections as they are. -->

## The story

## Questions

1. What made you drop the gap buffer on 11-18?

   Answer:

## Bits

- **2026-11-18 · dead end** One std::string for the whole document; inserting at the top of a
  3,000-line file moved every byte. *"..."* (transcript 3316445b 2026-11-18T11:02)
- ...
```

- The author's sections are "The story" and every "Answer:" under a question. `--again` keeps "The
  story" verbatim, and keeps each answer under its question when the same question comes back (by
  its text); an answered question that does not come back is kept too, at the end of Questions.
- The bits are the tool's. The author may delete or edit any of them; `--again` replaces them all
  (it says so in the comment).

### The plan reads the story

`commandPlan` reads `story.md` when it exists in the idea's folder:

- The prompt gets three new values: the author's story (the section's text, or "(none)"), the
  answers (question and answer pairs, answered ones only), and the bits (as written in the file).
- The plan prompt says: the story is the author's and is told as they tell it; the chapters may
  follow its order; a bit is a sourced fact and may go into `facts` with its source; nothing in the
  story or bits is changed or added to.
- Each chapter gets a new optional line, `story:`: which part of the author's story this chapter
  tells, in a few words ("the 11-18 rewrite, the timings"), or "none". Optional in `parsePlan`, so
  every existing plan still parses.
- When `story.md` exists but "The story" is empty, the plan prints "story.md has no story written:
  planning from the bits and answers only" and goes on.

### The drafts see the story

The draft prompt gets the author's story and the answers (not the bits: those reach a chapter only
through its `facts`, as every number does today), with the chapter's `story:` line, and the rule:
tell this part as the author told it, keep their quotes word for word, do not add events.

Every voice gets it (my call), each in its own shape: `guide` and `brief` may tell it in a line,
`story` builds on it. The `story` voice in `voices.md` (the default and the site's copy) today says
"how it was found, what was tried first and failed", which a model invents when it has nothing. It
becomes: tell the author's path from their story only; with no story, tell no path and say how it
works.

### The history

`story.md` becomes a tracked file. The history lives in the article folder, so it starts at
`article story` (a `story` step recorded with what it wrote), before the record exists. The builder
checks that `history.jsonl` and `.history/` work in a folder without `record.json`; `noteOutside`
at `plan` time then records the author's edits to `story.md` as theirs.

### The Writer app

In the ideas view (`examples/Writer/model/home.cpp`, `ideaActions`):

- accepted, no story: **Story**, Plan, Decline.
- accepted, with a story (`idea.story`): **Story again**, Plan, Decline.
- planned: Open, Plan again, and **Story** or **Story again**.

Reading an idea with a story shows `story.md` in the right panel's notes area instead of the notes
(the notes stay in the idea; they go to the plan as today), editable, saved with Ctrl+S or Save. The
save runs `article edited <slug> story.md` as other files do. `Idea` in `model/state.h` gets `story`
(bool) parsed from `ideas.json`.

### Tests

`test/t_story.pg`, against the fake claude with `test/replies/story.json`:

- `story` on an accepted idea writes `story.md` with bits, questions, an empty story; sets
  `idea.slug` and `idea.story`; status stays accepted; no `record.json`.
- A bit whose source file does not exist is dropped and counted.
- `--again` keeps the author's story and an answer whose question came back; replaces the bits.
- `plan` after `story` reuses the slug, passes the story into the prompt (the fake claude records the
  prompt), and a plan with and without `story:` lines both parse.
- The archive: a small fake `.jsonl` (user text, assistant text, a tool result, a queue line) gives
  a digest with only the two texts; an unchanged file is not digested again; a digest whose `.jsonl`
  is deleted stays; `forget` and a hand-deleted digest are never written again, even when the
  `.jsonl` grows; `article transcripts` shows "cited by" from a `story.md`.
- `story` on a planned idea writes `story.md` in the existing folder; `plan --again` reads it.
- A missing `devlog` or `transcripts` source is skipped, not fatal.

## Left to the builder

- The exact prompt wording (`prompts/story.md`); the author will tune it.
- How the digest streams and what it skips, within "user and assistant text with timestamps".
- How the tool recognises "a source that does not exist" for kinds other than a path, a commit and
  a transcript (a heading inside a note: keep it if the file exists).
- The model for the step in `config.json` (`"story": "opus"` is my call: it reads a lot and judges
  what matters).
- Where the README documents the step (between `accept` and `plan` in "The steps, in order").
