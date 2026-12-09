Find the story behind an article idea for the ColumbaEngine blog: the moments of the author's
work that a reader would want told, so the author can write the story themself.

The idea:
- title: {{title}}
- question: {{question}}
- why it is worth reading: {{why}}
- the author's notes: {{ideaNotes}}
- sources:
{{sources}}

The author's direction for this search: {{direction}}

The commits the idea names (the tool ran `git log --stat` on them):

{{commits}}

Where to look (read-only; a folder marked "(not available)" is missing):

- the engine's repository: {{engine}}
- the specs and plans written before and while building: {{specs}}
- the author's memory notes (one fact a file, with dates): {{notes}}
- the author's devlog (Obsidian: Days/ a note per day, Topics/, Open points.md): {{devlog}}
- the transcripts of the author's sessions with Claude, one digest a session
  (`<session id>.md`, every message under a `## <timestamp> user|assistant` line; cite a session
  by its whole id, the file name without `.md`): {{transcripts}}

The transcripts are large: never read one whole. Grep them for what the idea names (commit hashes,
file and function names, the idea's own words), then read around the lines that match. The user's
messages are the author's own words; Claude's are not.

Find the moments that change how this story is told, not every commit:

- a decision, and what it was chosen over
- a dead end: what was tried first and dropped, and why
- a measure: a number before and after, a profile, a benchmark
- a bug or a surprise found on the way
- the author's own words at the time (a decision said, a doubt, a frustration)

For each, give:

- when: its date, YYYY-MM-DD
- kind: one of decision, dead end, measure, bug, surprise, words
- what: what happened, in one or two plain sentences
- quote: the author's or the text's exact words when they say it best, copied verbatim from the
  source (the tool checks it there and takes off a quote it does not find); "" when there is
  none. A "words" moment always has a quote, and it is the author's (a user message), never
  Claude's
- source: where the author can open it: a file path (with `:line` or `#heading` when it helps), a
  commit hash, or `transcript <session id> <timestamp>` for a transcript message

Give the moments in date order, at most about 25. Never give a moment you did not read in a
source; a moment whose source cannot be opened is dropped by the tool.

Then give 3 to 6 questions to the author: about something the sources show happened but not why,
or a choice whose reason is not written anywhere. Name the moment in the question ("The devlog says
you dropped the gap buffer on 11-18. What made you drop it?").
