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
