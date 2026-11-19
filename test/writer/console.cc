#include "gtest/gtest.h"

#include "model/console.h"

using namespace writer;

namespace
{
    Selection selectionOf(size_t fromLine, size_t fromColumn, size_t toLine, size_t toColumn, const std::string& text)
    {
        Selection s;
        s.file = "chapters/01.md";
        s.fromLine = fromLine;
        s.fromColumn = fromColumn;
        s.toLine = toLine;
        s.toColumn = toColumn;
        s.text = text;
        return s;
    }
}

TEST(WriterConsole, ParsesConversation)
{
    auto json = Json::parse(R"({"turns": [
        {"request": "Shorter", "reply": "Done.", "file": "chapters/01.md", "selection": "A table", "proposal": "1-1", "outcome": "accepted"},
        {"request": "Why?", "reply": "Because.", "file": "", "selection": "", "proposal": null, "outcome": ""}],
        "proposal": {"id": "2-3", "why": "Tidier.", "changes": [{"file": "plan.md", "before": "a", "after": "b", "from": "1:0", "to": "1:1"}],
                     "dropped": [{"file": "x.md", "why": "not a file the console may change"}]}})");
    auto conversation = parseConversation(json);
    ASSERT_TRUE(conversation.has_value());
    ASSERT_EQ(conversation->turns.size(), 2u);
    EXPECT_EQ(conversation->turns[0].request, "Shorter");
    EXPECT_EQ(conversation->turns[0].selection, "A table");
    EXPECT_EQ(conversation->turns[0].outcome, "accepted");
    EXPECT_EQ(conversation->turns[1].outcome, "");
    ASSERT_TRUE(conversation->pending.has_value());
    EXPECT_EQ(conversation->pending->id, "2-3");
    ASSERT_EQ(conversation->pending->changes.size(), 1u);
    EXPECT_EQ(conversation->pending->changes[0].after, "b");
    ASSERT_EQ(conversation->pending->dropped.size(), 1u);
    EXPECT_EQ(conversation->pending->dropped[0].file, "x.md");

    EXPECT_FALSE(parseConversation(Json::parse("[]")).has_value());
}

TEST(WriterConsole, NullProposalIsNone)
{
    EXPECT_FALSE(parseProposal(Json()).has_value());
    auto conversation = parseConversation(Json::parse(R"({"turns": [], "proposal": null})"));
    ASSERT_TRUE(conversation.has_value());
    EXPECT_FALSE(conversation->pending.has_value());
    EXPECT_EQ(askReply(Json::parse(R"({"reply": "Hi.", "proposal": null})")), std::optional<std::string>("Hi."));
}

TEST(WriterConsole, AskArgsByteColumns)
{
    auto args = askArgs("a-b", "Shorter", "chapters/01.md", selectionOf(0, 4, 1, 2, "xx"));
    EXPECT_EQ(args, (std::vector<std::string>{"ask", "a-b", "Shorter", "--file", "chapters/01.md", "--from", "1:4", "--to", "2:2"}));
    EXPECT_EQ(askArgs("a-b", "Why?", "plan.md", std::nullopt), (std::vector<std::string>{"ask", "a-b", "Why?", "--file", "plan.md"}));
    EXPECT_EQ(askArgs("a-b", "Why?", "", std::nullopt), (std::vector<std::string>{"ask", "a-b", "Why?"}));
}

TEST(WriterConsole, ProposalTextMarksLines)
{
    Proposal p;
    p.changes.push_back({"plan.md", "a\nb", "c"});
    p.dropped.push_back({"x.md", "not a file the console may change"});
    const std::string text = proposalText(p);
    EXPECT_NE(text.find("plan.md\n- a\n- b\n+ c"), std::string::npos) << text;
    EXPECT_NE(text.find("not proposed: x.md: not a file the console may change"), std::string::npos) << text;

    Proposal cut;
    cut.changes.push_back({"chapters/01.md", "gone", ""});
    EXPECT_NE(proposalText(cut).find("- gone"), std::string::npos);
}

TEST(WriterConsole, ConversationTextShowsTurns)
{
    Conversation c;
    c.turns.push_back({"Shorter", "Done.", "chapters/01.md", "A table", "accepted"});
    const std::string text = conversationText(c);
    // Plain text: the box shows Markdown's markers as typed
    EXPECT_EQ(text, "You: Shorter\n   about «A table»\nClaude: Done.\n   (accepted)");
    c.turns.push_back({"Why?", "Because.", "", "", ""});
    EXPECT_EQ(conversationText(c), "You: Shorter\n   about «A table»\nClaude: Done.\n   (accepted)\n\nYou: Why?\nClaude: Because.");
}

TEST(WriterConsole, SelectionLabelCutsOnACodePoint)
{
    EXPECT_EQ(selectionLabel(selectionOf(11, 0, 14, 3, "The VM")), "About lines 12–15: «The VM»");
    EXPECT_EQ(selectionLabel(selectionOf(2, 0, 2, 3, "abc")), "About line 3: «abc»");
    // 39 ASCII bytes then é (2 bytes): the cut at 40 bytes keeps é whole or leaves it out
    const std::string label = selectionLabel(selectionOf(0, 0, 0, 50, std::string(39, 'x') + "é and more"));
    EXPECT_EQ(label, "About line 1: «" + std::string(39, 'x') + "…»");
}

TEST(WriterConsole, EditedArgsByKind)
{
    FileEntry kept;
    kept.kind = FileKind::Kept;
    kept.rel = "chapters/01.md";
    kept.path = "/w/articles/a-b/chapters/01.md";
    EXPECT_EQ(editedArgs("a-b", kept, false), (std::vector<std::string>{"edited", "a-b", "chapters/01.md"}));
    EXPECT_EQ(editedArgs("a-b", kept, true), (std::vector<std::string>{"edited", "a-b", "chapters/01.md", "--outside"}));

    FileEntry guide;
    guide.kind = FileKind::Writer;
    guide.path = "/w/guide.md";
    EXPECT_EQ(editedArgs("a-b", guide, false), (std::vector<std::string>{"edited", "-", "guide.md"}));

    FileEntry draft;
    draft.kind = FileKind::Draft;
    draft.rel = "chapters/01-guide.md";
    EXPECT_TRUE(editedArgs("a-b", draft, false).empty());
}

// The console's lines: the turns before the last greyed, the last as it is, Claude thinking apart
TEST(WriterConsole, ConversationLinesDimAllButTheLastTurn)
{
    Conversation c;
    c.turns.push_back({"First", "One.", "", "", "accepted"});
    c.turns.push_back({"Second", "Two.", "", "", ""});
    auto lines = conversationLines(c, "");
    ASSERT_EQ(lines.size(), 6u);
    EXPECT_EQ(lines[0].text, "You: First");
    EXPECT_EQ(lines[0].kind, ConsoleLineKind::Old);
    EXPECT_EQ(lines[2].kind, ConsoleLineKind::Old);      // (accepted)
    EXPECT_EQ(lines[3].text, "");
    EXPECT_EQ(lines[4].text, "You: Second");
    EXPECT_EQ(lines[4].kind, ConsoleLineKind::Last);
    EXPECT_EQ(lines[5].kind, ConsoleLineKind::Last);

    // A request running: every turn is old, the request is the last, Claude thinking its own kind
    auto thinking = conversationLines(c, "Third");
    EXPECT_EQ(thinking[4].kind, ConsoleLineKind::Old);
    EXPECT_EQ(thinking[thinking.size() - 2].text, "You: Third");
    EXPECT_EQ(thinking[thinking.size() - 2].kind, ConsoleLineKind::Last);
    EXPECT_EQ(thinking.back().text, "Claude is thinking…");
    EXPECT_EQ(thinking.back().kind, ConsoleLineKind::Thinking);

    // Nothing yet: the hint
    auto empty = conversationLines(Conversation(), "");
    ASSERT_FALSE(empty.empty());
    EXPECT_EQ(empty[0].kind, ConsoleLineKind::Hint);
}

// The proposal shown in the editor as a git diff: removed lines "- ", added "+ ", the others "  "
TEST(WriterConsole, DiffLinesLikeGit)
{
    auto lines = diffLines("a\nb\nc", "a\nB\nc");
    ASSERT_EQ(lines.size(), 4u);
    EXPECT_EQ(lines[0].text, "  a");
    EXPECT_EQ(lines[0].kind, DiffKind::Same);
    EXPECT_EQ(lines[1].text, "- b");
    EXPECT_EQ(lines[1].kind, DiffKind::Removed);
    EXPECT_EQ(lines[2].text, "+ B");
    EXPECT_EQ(lines[2].kind, DiffKind::Added);
    EXPECT_EQ(lines[3].text, "  c");

    auto added = diffLines("a\nc", "a\nb\nc");
    ASSERT_EQ(added.size(), 3u);
    EXPECT_EQ(added[1].text, "+ b");

    auto cut = diffLines("a\nb\nc", "a\nc");
    ASSERT_EQ(cut.size(), 3u);
    EXPECT_EQ(cut[1].text, "- b");

    // A moved line: cut in one place, added in the other
    auto moved = diffLines("one\ntwo\nthree", "two\nthree\none");
    int removed = 0, put = 0;
    for (const auto& l : moved)
    {
        removed += l.kind == DiffKind::Removed;
        put += l.kind == DiffKind::Added;
    }
    EXPECT_EQ(removed, 1);
    EXPECT_EQ(put, 1);
}

TEST(WriterConsole, ParsesProposalView)
{
    auto view = parseProposalView(Json::parse(R"({"proposal": {"id": "1-2", "why": "Shorter.", "problem": null,
        "files": [{"file": "chapters/01.md", "current": "a\n", "applied": "b\n"}]}})"));
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->id, "1-2");
    EXPECT_EQ(view->problem, "");
    ASSERT_EQ(view->files.size(), 1u);
    EXPECT_EQ(view->files[0].file, "chapters/01.md");
    EXPECT_EQ(view->files[0].applied, "b\n");

    auto stale = parseProposalView(Json::parse(R"({"proposal": {"id": "1-2", "why": "", "problem": "gone", "files": []}})"));
    ASSERT_TRUE(stale.has_value());
    EXPECT_EQ(stale->problem, "gone");

    EXPECT_FALSE(parseProposalView(Json::parse(R"({"proposal": null})")).has_value());
}

// The visual marker the cursor's line is in, made one line as the tool makes it
TEST(WriterConsole, MarkerAtFindsTheMarkerAroundTheLine)
{
    const std::vector<std::string> lines{"Text.", "<!-- visual: lookup   times -->", "More.", "<!--  visual: the passes", "  of the compiler -->", "<!-- number: x -->", "End."};
    EXPECT_EQ(markerAt(lines, 1), std::optional<std::string>("lookup times"));
    EXPECT_EQ(markerAt(lines, 3), std::optional<std::string>("the passes of the compiler"));
    EXPECT_EQ(markerAt(lines, 4), std::optional<std::string>("the passes of the compiler"));
    EXPECT_FALSE(markerAt(lines, 0).has_value());
    EXPECT_FALSE(markerAt(lines, 5).has_value());
    EXPECT_FALSE(markerAt(lines, 9).has_value());
}

TEST(WriterConsole, FigureForMatchesByText)
{
    Chapter c;
    Figure a;
    a.id = "01-1";
    a.marker = "lookup times";
    c.figures.push_back(a);
    ASSERT_NE(figureFor(c, "lookup times"), nullptr);
    EXPECT_EQ(figureFor(c, "lookup times")->id, "01-1");
    EXPECT_EQ(figureFor(c, "lookup time"), nullptr);
}

// A request about a figure (the cursor on its marker) names it, for the console's Claude to fix it
TEST(WriterConsole, AskArgsWithAFigure)
{
    EXPECT_EQ(askArgs("a-b", "Labels overlap", "chapters/01.md", std::nullopt, "01-1"),
              (std::vector<std::string>{"ask", "a-b", "Labels overlap", "--file", "chapters/01.md", "--figure", "01-1"}));
    EXPECT_EQ(askArgs("a-b", "Why?", "chapters/01.md", std::nullopt, ""),
              (std::vector<std::string>{"ask", "a-b", "Why?", "--file", "chapters/01.md"}));
}

// How alike two markers are, as the tool counts it: the share of the longer one's words both hold
TEST(WriterConsole, MarkerLikeness)
{
    EXPECT_DOUBLE_EQ(markerLikeness("the passes of the compiler", "the passes, in order"), 0.5);
    EXPECT_DOUBLE_EQ(markerLikeness("Lookup times", "lookup times"), 1.0);
    EXPECT_DOUBLE_EQ(markerLikeness("", "anything"), 0.0);
    EXPECT_DOUBLE_EQ(markerLikeness("", ""), 0.0);
}

// The left-behind figures offered on a marker: the most alike first, at most `most`
TEST(WriterConsole, DetachedByLikeness)
{
    std::vector<Figure> detached(3);
    detached[0].id = "01-1";
    detached[0].marker = "a map of the heap";
    detached[1].id = "01-2";
    detached[1].marker = "figure A, one character and its glyph";
    detached[2].id = "01-3";
    detached[2].marker = "figure B, one pen";
    auto offered = detachedByLikeness(detached, "figure A, one character and what its glyph does", 2);
    ASSERT_EQ(offered.size(), 2u);
    EXPECT_EQ(offered[0]->id, "01-2");
    EXPECT_EQ(offered[1]->id, "01-3");
}

TEST(WriterConsole, AttachAndDetachArgs)
{
    EXPECT_EQ(attachArgs("a-b", "01-5", 1, "figure A"),
              (std::vector<std::string>{"visual-attach", "a-b", "01-5", "1", "--marker", "figure A"}));
    EXPECT_EQ(detachArgs("a-b", "01-5"), (std::vector<std::string>{"visual-detach", "a-b", "01-5"}));
}
