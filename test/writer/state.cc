#include "gtest/gtest.h"

#include "model/state.h"

#include <fstream>
#include <sstream>

using namespace writer;

namespace
{
    std::string readData(const std::string& name)
    {
        std::ifstream in(std::string(WRITER_TEST_DATA) + "/" + name);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }
}

TEST(WriterState, TheRealArticleParses)
{
    auto json = lastJsonLine("8 bytes per Value on this platform.\n" + readData("state-real.json") + "\n\n");
    ASSERT_TRUE(json.has_value());
    auto state = parseState(*json);
    ASSERT_TRUE(state.has_value());

    EXPECT_EQ(state->slug, "when-can-a-compiler-delete-a-b");
    EXPECT_EQ(state->theme, "vm-performance");
    ASSERT_EQ(state->chapters.size(), 6u);
    EXPECT_EQ(state->chapters[0].drafts, (std::vector<std::string>{"guide", "story", "brief"}));
    EXPECT_TRUE(state->chapters[0].hasCode);
    EXPECT_FALSE(state->chapters[0].hasKept);
    EXPECT_EQ(state->chapters[0].kept, "");
    EXPECT_FALSE(state->published);
    EXPECT_EQ(state->next.step, "pick");
    EXPECT_EQ(state->next.n, 1);
    EXPECT_TRUE(state->next.needsAuthor);
    EXPECT_EQ(state->next.args, (std::vector<std::string>{"pick", "when-can-a-compiler-delete-a-b", "1"}));
}

TEST(WriterState, LastJsonLineIsTheLastNonEmptyLine)
{
    auto json = lastJsonLine("8 bytes per Value on this platform.\n{\"a\":1}\n\n");
    ASSERT_TRUE(json.has_value());
    EXPECT_EQ((*json)["a"], 1);

    EXPECT_FALSE(lastJsonLine("{\"a\":1}\n[Error]: Runtime error occurred\n").has_value());
    EXPECT_FALSE(lastJsonLine("").has_value());
    EXPECT_FALSE(lastJsonLine("\n\n").has_value());
}

TEST(WriterState, CommandFailedOnCodeOrRuntimeError)
{
    EXPECT_TRUE(commandFailed(0, "8 bytes\n\x1b[31m[Error]: Runtime error occurred\x1b[0m\n"));
    EXPECT_FALSE(commandFailed(0, "ok\n"));
    EXPECT_TRUE(commandFailed(1, ""));
}

TEST(WriterState, StripAnsi)
{
    EXPECT_EQ(stripAnsi("\x1b[31m[Error]: x\x1b[0m"), "[Error]: x");
    EXPECT_EQ(stripAnsi("plain"), "plain");
}

TEST(WriterState, AStateMissingNextIsRefused)
{
    auto json = Json::parse(readData("state-real.json"));
    json.erase("next");
    EXPECT_FALSE(parseState(json).has_value());

    auto badChapter = Json::parse(readData("state-real.json"));
    badChapter["chapters"][0]["files"]["drafts"] = 3;
    EXPECT_FALSE(parseState(badChapter).has_value());
}

TEST(WriterState, KeptEditedAndPublished)
{
    auto json = Json::parse(readData("state-real.json"));
    json["chapters"][0]["kept"] = "mine";
    json["chapters"][0]["edited"] = true;
    json["published"] = {{"path", "/site/src/content/blog/x.md"}, {"date", "2026-11-16"}};
    json["posts"] = 2;
    auto state = parseState(json);
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(state->chapters[0].kept, "mine");
    EXPECT_TRUE(state->chapters[0].edited);
    EXPECT_TRUE(state->published);
    EXPECT_EQ(state->publishedPath, "/site/src/content/blog/x.md");
    EXPECT_EQ(state->posts, 2);
}

TEST(WriterState, ArticlesAndIdeas)
{
    auto articles = parseArticles(Json::parse(R"([{"slug":"a-b","title":"A b","next":{"step":"draft","n":2,"label":"draft chapter 2","args":["draft","a-b","2"],"needsAuthor":false}}])"));
    ASSERT_TRUE(articles.has_value());
    ASSERT_EQ(articles->size(), 1u);
    EXPECT_EQ((*articles)[0].next.step, "draft");

    auto ideas = parseIdeas(Json::parse(R"({"lastScan":{"commit":null,"time":0},"ideas":[
        {"id":1,"title":"One","question":"Q?","why":"W","sources":[],"theme":"vm","status":"new","created":1,"slug":null},
        {"id":2,"title":"Two","status":"planned","slug":"two"}]})"));
    ASSERT_TRUE(ideas.has_value());
    ASSERT_EQ(ideas->size(), 2u);
    EXPECT_EQ((*ideas)[0].slug, "");
    EXPECT_EQ((*ideas)[1].slug, "two");
    EXPECT_EQ((*ideas)[1].status, "planned");

    EXPECT_FALSE(parseIdeas(Json::parse("[]")).has_value());
}

// The instructions the chapter was last drafted with; "" when none, or from a tool before them
TEST(WriterState, ChapterInstructions)
{
    auto json = Json::parse(readData("state-real.json"));
    json["chapters"][0]["instructions"] = "Shorter";
    auto state = parseState(json);
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(state->chapters[0].instructions, "Shorter");
    EXPECT_EQ(state->chapters[1].instructions, "");
}

TEST(WriterState, IdeaNotesAndSources)
{
    auto json = Json::parse(R"({"ideas":[{"id":1,"title":"A","status":"accepted","notes":"line one\nline two","sources":["a.cpp","b.md"]},{"id":2,"title":"B","status":"new"}]})");
    auto ideas = parseIdeas(json);
    ASSERT_TRUE(ideas.has_value());
    ASSERT_EQ(ideas->size(), 2u);
    EXPECT_EQ((*ideas)[0].notes, "line one\nline two");
    EXPECT_EQ((*ideas)[0].sources, (std::vector<std::string>{"a.cpp", "b.md"}));
    EXPECT_EQ((*ideas)[1].notes, "");
    EXPECT_TRUE((*ideas)[1].sources.empty());

    auto withStory = parseIdeas(Json::parse(R"({"ideas":[{"id":1,"title":"A","status":"accepted","slug":"a","story":true},{"id":2,"title":"B","status":"new"}]})"));
    ASSERT_TRUE(withStory.has_value());
    EXPECT_TRUE((*withStory)[0].story);
    EXPECT_FALSE((*withStory)[1].story);
}

TEST(WriterState, ArticleNumbers)
{
    auto json = Json::parse(R"([{"slug":"a-b","title":"A b","chapters":6,"kept":3,"published":true},{"slug":"c-d","title":"C d"}])");
    auto articles = parseArticles(json);
    ASSERT_TRUE(articles.has_value());
    ASSERT_EQ(articles->size(), 2u);
    EXPECT_EQ((*articles)[0].chapters, 6);
    EXPECT_EQ((*articles)[0].kept, 3);
    EXPECT_TRUE((*articles)[0].published);
    EXPECT_EQ((*articles)[1].chapters, 0);
    EXPECT_EQ((*articles)[1].kept, 0);
    EXPECT_FALSE((*articles)[1].published);
}

// Whether the chapter's part of the plan changed since it was kept; false from a tool before it
TEST(WriterState, ParsesPlanChanged)
{
    auto json = Json::parse(readData("state-real.json"));
    json["chapters"][0]["planChanged"] = true;
    json["chapters"][0]["answers"] = "what we saw";
    auto state = parseState(json);
    ASSERT_TRUE(state.has_value());
    EXPECT_TRUE(state->chapters[0].planChanged);
    EXPECT_EQ(state->chapters[1].answers, "");
    EXPECT_FALSE(state->chapters[1].planChanged);
    EXPECT_EQ(state->chapters[0].answers, "what we saw");
}

// A chapter's figures: by marker, their candidates and the one chosen (none: 0)
TEST(WriterState, ParsesFigures)
{
    auto json = Json::parse(readData("state-real.json"));
    json["chapters"][0]["figures"] = Json::parse(R"([{"id": "01-1", "marker": "lookup times", "chosen": 2,
        "candidates": [{"n": 1, "kind": "bar", "source": "pgscript", "flags": ["numbers not in the chapter: 412"]},
                       {"n": 2, "kind": "svg", "source": "claude", "flags": []}]},
        {"id": "01-2", "marker": "the passes", "chosen": null, "candidates": []}])");
    auto state = parseState(json);
    ASSERT_TRUE(state.has_value());
    ASSERT_EQ(state->chapters[0].figures.size(), 2u);
    const Figure& f = state->chapters[0].figures[0];
    EXPECT_EQ(f.id, "01-1");
    EXPECT_EQ(f.marker, "lookup times");
    EXPECT_EQ(f.chosen, 2);
    ASSERT_EQ(f.candidates.size(), 2u);
    EXPECT_EQ(f.candidates[0].kind, "bar");
    EXPECT_EQ(f.candidates[0].flags, std::vector<std::string>{"numbers not in the chapter: 412"});
    EXPECT_EQ(f.candidates[1].source, "claude");
    EXPECT_EQ(state->chapters[0].figures[1].chosen, 0);
    EXPECT_TRUE(state->chapters[1].figures.empty());
}

// The figures no marker holds, under the marker they had (to attach by hand); none listed: empty
TEST(WriterState, ParsesDetachedFigures)
{
    auto json = Json::parse(readData("state-real.json"));
    auto none = parseState(json);
    ASSERT_TRUE(none.has_value());
    EXPECT_TRUE(none->detached.empty());
    json["detached"] = Json::parse(R"([{"id": "01-5", "marker": "figure A, one character", "chosen": 2,
        "candidates": [{"n": 1, "kind": "svg", "source": "claude", "flags": []}, {"n": 2, "kind": "svg", "source": "claude", "flags": []}]}])");
    auto state = parseState(json);
    ASSERT_TRUE(state.has_value());
    ASSERT_EQ(state->detached.size(), 1u);
    EXPECT_EQ(state->detached[0].id, "01-5");
    EXPECT_EQ(state->detached[0].marker, "figure A, one character");
    EXPECT_EQ(state->detached[0].chosen, 2);
    EXPECT_EQ(state->detached[0].candidates.size(), 2u);
}
