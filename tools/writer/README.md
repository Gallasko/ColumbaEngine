# article — the writing tool for columbaengine.org

A command-line tool in PgScript that helps write the blog's articles: it finds ideas in recent
work, makes a teaching plan, drafts each chapter in several voices, pulls the engine code a chapter
needs, joins the kept chapters into the site, and prepares the Reddit and X posts. Claude drafts,
through `claude -p` on your subscription (no API key); it only reads and answers, the tool writes
every file.

## Setup

```bash
alias article='/home/corse/Documents/PgEngine/release/PgCompilerBootstrap /home/corse/Documents/PgEngine/tools/writer/article.pg'
```

The site is `/home/corse/Documents/AstroTest` (or `$ARTICLE_SITE`). The first run writes the
defaults into `<site>/writer/`, never over a file you changed:

| File | What it is |
|---|---|
| `config.json` | paths (claude, engine, notes, site; sessions, transcripts, devlog for the story step), the author, the model of each step |
| `guide.md` | the teaching rules every step follows: edit it to tune the articles |
| `voices.md` | the voices, a `## name` section each; every chapter is drafted in each |
| `themes.json` | a theme → where its posts go |
| `questions.md` | paste questions people ask; the ideas step reads it |

## The steps, in order

```bash
article ideas                      # new ideas from your commits, notes, questions (Claude reads, read-only)
article ideas --again              # the last 60 days again, whatever the last scan covered (--days N for another window)
article ideas "about the VM"       # steer one run; it asks even when nothing changed
article ideas list                 # by status: new, accepted, planned, written, declined
article accept 2                   # keep a new idea for later (no Claude call); article decline <id> drops one
article restore 2                  # a declined idea back to sort
article idea "My own idea" "notes" # add yours, accepted; the notes go to Claude when it is planned
article notes 7 "what I have in mind"   # change an idea's notes, until it is planned
article story 3                    # writer/articles/<slug>/story.md: the moments found, questions; write your story in it
article story 3 --again "the timings"   # the moments found again (a direction steers it); your story and answers kept
article plan 3                     # writer/articles/<slug>/plan.md: edit it before drafting
article code <slug> 2              # code/02.md, the engine code chapter 2 needs (draft runs it when missing)
article draft <slug> 2             # chapters/02-<voice>.md in every voice (--again to redo)
article draft <slug> 2 --again "Shorter, with a table"   # instructions steer this draft; the record keeps them
article pick <slug> 2 story        # keep a draft as chapters/02.md (edit it freely after)
article mine <slug> 3              # or write chapters/03.md yourself and record it as yours
article stitch <slug>              # src/content/blog/<slug>.md in the site, and the checks of the thread
article share <slug>               # the posts, with ?from= tags, printed to paste
article status <slug>              # where the article stands
article state <slug>               # the same as JSON with the next step (the Writer app reads it)
article articles --json            # every article and its next step; article ideas list --json for the ideas
```

`state`'s `next.args` is the command to run. For `pick` it has two shapes: when the chapter's kept
file already holds a draft's text, `["pick", slug, n, voice]` with `needsAuthor: false` (run it as
it is); when the author must choose, `["pick", slug, n]` with `needsAuthor: true` (add the voice of
the draft they keep). A caller adds a voice only when `needsAuthor` is true. A last line that is not
JSON is a failure whatever the exit code (the engine exits 0 on a runtime error).

```bash
```

Then commit and deploy the site yourself. `plan.md` is yours to edit at any time: add, remove or
rename chapters, change the reader; the next command follows it.

## The story

`article story <id>` (a new, accepted or planned idea) fixes the article's slug and writes
`story.md`: the moments Claude found in your work (each with its date, its kind and a source you
can open: a file, a commit or `transcript <session> <time>`; a moment whose source cannot be
found is dropped), questions about what the sources do not explain, and an empty "The story"
section. Write your story there and answer the questions: `plan` reads both, and the moments as
sourced facts; each chapter of the plan says in `story:` which part of your story it tells, and
the drafts tell it in your words. `--again` finds the moments again: your story and every answer
are kept, the moments replaced. Claude reads the engine, the specs and plans, the memory notes
(`notes`), the devlog (`devlog`) and the transcript archive (`transcripts`); a folder missing is
skipped. The prompt is `prompts/story.md`.

## The transcript archive

Claude Code deletes a session's transcript (`sessions`, its `.jsonl` files) after 30 days. The
archive (`transcripts`, outside every repository: every word of every session) keeps a digest a
session, the user's and Claude's texts with their times, until you delete it; the tool never
deletes one.

```bash
article transcripts                 # the sessions, newest first, and the stories that cite them
article transcripts --update        # new and changed sessions digested (article story runs it first)
article transcripts forget <id>     # a digest deleted, never written again (deleting the file by hand does the same)
```

## What is recorded

`writer/articles/<slug>/record.json`: the idea, the reader, per chapter the drafts made, the voice
kept and how much you changed it (`edited`, 0 to 1), the checks, the posts and their tags. The tags
are what the site's analytics see in `?from=`, so every visit can be traced to its post, and every
article to how it was written. `writer/last-call.json` holds the last Claude call (prompt, answer),
to see what went wrong.

`writer/articles/<slug>/history.jsonl`: every change to the article, one JSON object a line,
appended: who made it (`author`, `claude`, `tool`), what (`kind`), and the parts of the files that
changed (`hunks`: `{file, at, before, after}`, by line). The tracked files are `plan.md`,
`plan-new.md`, `story.md`, `chapters/NN.md` and `code/NN.md`; the first time the history sees one it writes
a `baseline` with its whole text. `.history/` beside it keeps what the history last saw of each.
`article edited <slug> <file>` records the author's change (the Writer runs it after every save;
`--outside` when the change was made elsewhere). The writer-wide files (`guide.md`, `voices.md`,
`questions.md`) have theirs in `writer/history.jsonl`: `article edited - guide.md`.

Every step is in it too (`plan`, `code`, `draft`, `pick`, `mine`, `stitch`, `share`), and before a
step writes, the changes you made since are recorded as yours. Keeping a chapter (`pick`, `mine`)
remembers its part of the plan (`planAtKeep`): when that part changes, `state` says
`planChanged`, until the chapter is kept again or `article fits <slug> <n>` says it still fits.

## The console

`article ask <slug> "<request>" [--file F] [--from L:C --to L:C]` is one turn of the article's
conversation with Claude (the Writer's console): it sees the plan, the open file, the selection
and the last 12 turns (since `article converse <slug> --new`), and answers; when you asked for a
change it proposes one as `{file, before, after}` changes to `plan.md` or `chapters/NN.md`, kept in
`proposal.json` until `article apply <slug> <id>` writes them (all or none: a change whose text
is gone fails the whole proposal) or `article reject <slug> <id>`. A new turn replaces a pending
proposal. `article conversation <slug> --json` gives the turns and their outcomes.

## Figures

A chapter asks for a figure with a marker in its own file (`chapters/NN.md`):
`<!-- visual: what it shows -->`. `article visual <slug> <n>` asks Claude to describe 2 or 3
candidates for each marker without one (`--marker "<text>"` for one marker, `--again ["note"]` for
a new round); the tool draws them as SVG in PgScript (`lib/svg.pg`, `lib/charts.pg`: bar and line
charts, `lib/flow.pg`: boxes and arrows). When no kind fits, Claude writes the SVGs itself. Each
figure is a folder `visuals/NN-k/` (`figure.json`, `<n>.json` descriptions, `<n>.svg`
drawings); a marker finds its figure by its text. `article visual-pick <slug> <id> <k>` keeps one;
after editing a description, `article visual-draw <slug> <id>` draws it again. A chart number not
found in the chapter's facts, text or code is flagged. Every round, pick and redraw is in the
history.

Fallbacks, each one more candidate (name the figure by its id, or by `<n> --marker "<text>"` when
it has none yet): `article visual-claude <slug> <id> ["note"]` has Claude write the SVG;
`article visual-file <slug> <id> <path>` takes an `.svg`, `.png`, `.jpg`, `.jpeg` or `.webp`.
Every outside SVG is cleaned (`lib/svgclean.pg`): no script, foreignObject, `on*` attribute or
outside link; black and white become the site's ink and paper.

## Tests

```bash
cd /home/corse/Documents/PgEngine && release/PgCompilerBootstrap tools/writer/test/run.pg [group]
```

Groups: foundations, core, ideas, plan, draft, stitch, share, transcripts, story (and the others
in `test/run.pg`). Each command runs against a fake
`claude` (`test/fake-claude.sh`, answering from `test/replies/<step>.json`) in temporary folders:
the tests never spend your usage or touch the real site.
