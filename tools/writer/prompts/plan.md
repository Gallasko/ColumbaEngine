Make a teaching plan for an article on the ColumbaEngine blog.

The idea:
- title: {{title}}
- question: {{question}}
- why it is worth reading: {{why}}
- the author's notes: {{ideaNotes}}
- sources:
{{sources}}

The author's story:

{{story}}

The author's answers to questions about it:

{{answers}}

The moments found in their work, each with its source:

{{bits}}

The story is the author's: the plan tells it as they tell it, in their order when the chapters can
follow it. A moment is a sourced fact and may go into a chapter's facts with its source. Nothing in
the story or the moments is changed, and nothing is added to them: no event, no quote the author did
not write.

The engine's repository is {{engine}}; the author's notes are in {{notes}}. Read the sources (and
anything they lead to) before planning: the plan must rest on what the code and notes really say,
with the real numbers.

Follow the teaching rules of the system prompt. The plan gives:

- title: the article's title
- theme: one of {{themes}}
- reader: who the article is for (the default reader unless the subject asks for another)
- knows: what that reader already knows
- learns: what they know at the end
- question: the one question carried through the article
- chapters, in order, each one step of the answer, nothing used before it is explained:
  - title
  - answers: what this chapter answers, and how it follows from the previous one
  - core: the core topics it explains, comma separated (what only exists in ColumbaEngine or
    PgScript is always core; general programming never is, unless it is the subject)
  - code: the engine code it needs, said in words (a function, a file), or "none"
  - visual: the figure the chapter is built around, decided before the text: a worked example on
    one known case, said precisely enough to draw it (what is shown, the real values, what each
    label points at). Two ideas make two figures. "none" only when there is truly nothing to show
  - facts: the numbers and facts the chapter states, each with where it comes from, read from the
    sources ("map_numeric 1594 ms to 117 ms (notes/pgscript-table-int-keys.md)"), or "none". The
    drafts can only use the numbers written here: they do not read the sources
  - story: which part of the author's story this chapter tells, in a few words ("the first
    version, the 11-18 rewrite"), or "none"

The article is one subject in depth, not a whole architecture: two to four chapters, about 20
minutes of reading. When the idea covers more, plan the first subject in the order it was built
and leave the rest to later parts (name them in "learns", in one sentence). Every value on one
line.
