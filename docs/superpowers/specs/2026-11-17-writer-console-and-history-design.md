# Writer: the article console, proposals and the history — design

Agreed with the author 2026-11-17 (approval of this document pending). Builds on the Writer app
(`/examples/Writer/`) and the `article` tool (`/tools/writer/`), designs
`2026-11-16-writer-app-design.md` and `2026-11-17-writer-home-and-ideas-design.md`.

## Why

While writing, the author finds that a part of a chapter or of the plan is wrong. Today the only
ways to change it are to edit by hand or to draft a whole chapter again. The author wants to keep
the whole article in view at all times, and to talk with Claude about it: change the plan, or
rewrite, move or cut a passage they select. Claude's changes come as **proposals** the author
accepts or rejects. Every change, by the author or by Claude, goes into a **history** per article,
which will be used afterwards to improve the tool (nothing reads it automatically in this project).

## Goals

- **The outline**, always on the article screen: the plan's title and its chapters (number, title,
  the `answers:` line), each chapter's state (no draft / drafted / kept) and a **plan changed since
  kept** mark. A click on a chapter opens its kept file (or its first draft, or the plan when there
  is neither).
- **The console**, under the outline: one conversation per article. The author types; Claude
  answers in a few lines and, when the request asks for a change, with a **proposal**.
- **Asking about a selection:** text selected in the editor goes with the request ("About lines
  12–15: «The VM first…»" shows above the input). Without a selection the request is about the
  article (plan, open file).
- **A proposal** shows Claude's one-line reason and each change as the old text and the new text,
  with **Accept** and **Reject**. Answering in the console instead asks again; the new proposal
  replaces the old one (the old is recorded as superseded). Nothing touches a file before Accept.
- A proposal may change `plan.md` and the article's chapter files (`chapters/NN.md`, whether
  picked or the author's own in progress): rewrite, cut, add, or move a passage (cut in one place,
  inserted in another, in the same file or another chapter).
- **The history**, `writer/articles/<slug>/history.jsonl`, one JSON object a line, appended, never
  rewritten. It holds:
  - the author's edits, one event per save, as the parts that changed (before/after);
  - edits made outside the Writer, found the next time the file is opened or a command runs;
  - every console turn: the request, the selection, the exact prompt, the model, Claude's answer;
  - every proposal and its outcome: accepted, rejected, superseded, failed to apply;
  - an edit that follows an accepted proposal in the same file is linked to it (`follows`);
  - the existing steps: plan, code, draft, pick, mine, stitch, share.
- **Plan changed since kept:** when a chapter is kept (pick or mine), its section of `plan.md` is
  remembered; when that section later differs, the outline and the strip mark the chapter.
  Accepting a plan change only changes `plan.md`: kept text is never moved, merged or redrafted by
  itself. The mark goes away when the author presses **Still fits** on it (the chapter's current
  section is stored as its `planAtKeep`), or when the chapter is kept again (pick, mine).
  *(My call.)* A chapter's section is the raw text from its `## N.` line to the next `## `, matched
  by number; the article's own lines (`reader:`, `learns:`…) do not count. Inserting a chapter
  shifts the numbers, so every chapter after it is marked: that is right, since its kept file (by
  number) no longer matches its place in the plan.

## Non-goals

- Nothing reads the history to change prompts or behaviour (that is the later work it is for).
- No undo through the history; no history viewer in the app (the file is read by us, by hand or
  by tools, later).
- No live streaming of Claude's answer: a turn shows when it is complete.
- Drafts stay read-only: a request about a draft gets an answer, never a proposal on it.
- No history for ideas (they belong to no article yet); the `plan` event records the idea's id.

## Approaches

1. **The tool owns it** (chosen): new `article` commands make the console turn, apply or reject a
   proposal, and record edits; the app calls them as it calls every other step. Keeps the rule the
   tool already has (Claude reads and answers, the tool writes every file), one writer of
   `history.jsonl`, and the fake-claude tests.
2. The app calls `claude` itself: faster to show, but a second Claude caller in C++, a second
   history writer, and nothing testable with the existing fake.
3. A kept Claude session for the console (`--resume`): Claude would remember the conversation
   itself, but the history would no longer be the whole record and a turn could not be replayed.
   The tool replays the past turns from `history.jsonl` instead.

## The tool (`/tools/writer/`)

- **`lib/history.pg`**: `appendEvent(config, slug, event)` adds `time` and an `id`
  (`<time>-<counter>`), writes one line. Events have `kind` and `by` (`author` | `claude` |
  `tool`).
- **Line diff**: changes are stored as hunks `{file, at, before, after}` (`at`: first line,
  1-based; `before`/`after`: the lines as text), from a line LCS between the two texts.
- **Snapshots**: `writer/articles/<slug>/.history/<file path, '/' as '__'>`: the text the history
  last saw of each tracked file. Every command that writes such a file records the change and
  updates the snapshot.
- **Tracked files** *(my call)*: the article's editable files, `plan.md`, `plan-new.md`,
  `chapters/NN.md`, `code/NN.md`. The writer-wide files the app edits (`guide.md`, `voices.md`,
  `questions.md`) go to **`writer/history.jsonl`** with snapshots in `writer/.history/`, in the same
  format: they shape every article's output, so the later work needs them too.
- **First sight of a file** *(my call)*: a file with no snapshot gets a `baseline` event holding its
  whole text (by `tool`), not an edit; the history alone can then rebuild every file. An empty file
  (Write my own) gets a baseline with empty text.
- **`article edited <slug> <file> [--outside]`**: diffs the file against its snapshot; when they
  differ, one `edit` event (by `author`, `outside: true` when asked), `follows` set to the proposal
  id when the file's last event is that proposal's `accepted`; the snapshot updated. No change: no
  event. The app runs it after each save, and with `--outside` when it opens a file; every command
  runs the same check (as `--outside`) on the article's editable files before it writes any.
- **`article ask <slug> "<request>" [--file F] [--from L:C --to L:C]`**: one console turn.
  - The prompt (`prompts/ask.md`): the plan, the file asked about (`F`, the open file) in full, the
    selection with its line range, the conversation so far (this article's turns since the last
    `new conversation` event, at most the last 12, each with the request, the answer and the
    proposal's outcome), and the request.
  - The answer (schema step `ask`): `{reply, proposal}` where `proposal` is none or
    `{why, changes: [{file, before, after}]}`. `before` is text copied exactly from the file,
    `after` what replaces it (an empty `after` cuts; an insertion repeats a nearby passage in
    `before` with the new text added in `after`). Files: `plan.md` and the kept chapter files.
  - The tool checks every `before` occurs exactly once in its file. A change that does not match
    is dropped from the proposal and the turn says so; a proposal with none left is recorded as
    `failed`.
  - *(My call.)* A selection is pinned by its range, not by search: a change whose `before` is the
    selection stores `{from, to}` too, so a short or repeated phrase works. `apply` uses the range
    when the text there is still `before`, else falls back to "occurs exactly once", else fails
    (the author edited that place since).
  - Writes `writer/articles/<slug>/proposal.json` (the pending one, with its id; a new turn
    supersedes it) and the events `ask` and `proposal`. Prints the reply and the proposal for the
    app (last line JSON, as `state` does).
- **`article apply <slug> <proposal id>`**: checks every `before` still occurs once, applies all
  changes or none, updates snapshots, events `accepted` (with the hunks applied) or `failed`
  (with why), removes `proposal.json`.
- **`article reject <slug> <proposal id>`**: event `rejected`, removes `proposal.json`.
- **`article fits <slug> <n>`**: Still fits: stores chapter n's current section as `planAtKeep`,
  event `plan-fits`.
- **`article converse <slug> --new`**: a `new conversation` event (Claude forgets the turns before).
- **`article conversation <slug> --json`**: the turns since the last `new conversation` and the
  pending proposal, for the app to show when it opens the article.
- **Kept plan**: `pick` and `mine` store the chapter's plan section text in the record entry
  (`planAtKeep`); `state --json` gives each chapter `planChanged` (its current section differs;
  false when nothing was stored).
- Existing steps append their events (`plan`, `code`, `draft`, `pick`, `mine`, `stitch`, `share`)
  with their arguments, model, and the hunks of what they wrote to editable files.
- Model and tools for `ask`: `modelFor(config, "ask")` (configurable as the other steps are);
  Claude gets read access to the engine (as `code` has) so it can check what it says.

## The app (`/examples/Writer/`)

- The article screen gets a right column (my call: 380 px; the editor keeps the rest): the
  **outline** on top (scrolls when long), the **console** below it: the conversation (read-only
  multi-line box, Markdown: "**You:**", "**Claude:**"), the pending proposal card, the selection
  line, the input, **Send**, and **New conversation**.
- **The proposal card:** the reason, then per change the file and the old and new text (old lines
  marked `-`, new `+`, in a read-only box), **Accept** / **Reject**. Accept saves the open file
  first (as every command does), runs `apply`, reloads changed files; a failed apply shows why in
  the log and the card goes away (the history keeps it).
- **Keys:** Ctrl+L from the editor puts the keyboard on the console input and keeps the selection;
  Enter sends (Shift+Enter a new line); Escape back to the editor.
- **Edits recorded:** after every save, `edited <slug> <file>` (a query, on the main thread as
  `articles --json` is); on opening a file, `edited … --outside`.
- **Busy:** a turn is a command like the others: Send, Accept and Reject are off while one runs,
  and the console shows "Claude is thinking…".
- **Plan changed since kept:** the outline mark with its **Still fits** button, and the chapter's
  chip in the strip says so.
- **Writer-wide files:** after saving `guide.md`, `voices.md` or `questions.md`, the app runs
  `edited - <file>` (`-`: no article, the writer-wide history).

## Left to the builder

- The exact look of the outline and the proposal card within the existing colours and painter.
- The line diff algorithm (any LCS on lines; articles are a few hundred lines).
- The test replies for `ask` in `/tools/writer/test/replies/` (a proposal that applies, one whose
  `before` does not match, one with no proposal).
