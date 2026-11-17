#include "gtest/gtest.h"

#include "model/screen.h"

#include <fstream>
#include <sstream>

using namespace writer;

namespace
{
    const std::string Slug = "when-can-a-compiler-delete-a-b";

    ArticleState realState()
    {
        std::ifstream in(std::string(WRITER_TEST_DATA) + "/state-real.json");
        std::stringstream text;
        text << in.rdbuf();
        return *parseState(Json::parse(text.str()));
    }

    AppState appWith(const ArticleState& state, const std::string& open = "")
    {
        AppState app;
        app.article = state;
        app.openPath = open;
        return app;
    }

    NextStep step(const std::string& name, int n, const std::string& label, std::vector<std::string> args, bool needsAuthor)
    {
        NextStep next;
        next.step = name;
        next.n = n;
        next.label = label;
        next.args = std::move(args);
        next.needsAuthor = needsAuthor;
        return next;
    }
}

TEST(WriterScreen, ChipsOfTheRealArticle)
{
    Screen s = buildScreen(appWith(realState()));
    ASSERT_EQ(s.chips.size(), 1u + 6u + 2u);
    EXPECT_EQ(s.chips[0].label, "Plan");
    EXPECT_EQ(s.chips[0].kind, ChipKind::Done);
    EXPECT_EQ(s.chips[0].opens, "plan.md");
    EXPECT_EQ(s.chips[1].label, "1. A benchmark made of thrown-away comparisons");
    EXPECT_EQ(s.chips[1].kind, ChipKind::Author);
    EXPECT_EQ(s.chips[1].opens, "chapters/01-guide.md");
    EXPECT_EQ(s.chips[2].kind, ChipKind::Todo);
    EXPECT_EQ(s.chips[2].opens, "");
    EXPECT_EQ(s.chips[7].label, "Stitch");
    EXPECT_EQ(s.chips[7].kind, ChipKind::Todo);
    EXPECT_EQ(s.chips[8].label, "Share");
    EXPECT_EQ(s.chips[8].opens, "");          // no post yet
    EXPECT_EQ(s.title, "When can a compiler delete `a == b;`?");
}

TEST(WriterScreen, KeepThisDraftNeedsADraftOfThatChapterOpen)
{
    Screen none = buildScreen(appWith(realState()));
    EXPECT_EQ(none.main.label, "Keep this draft");
    EXPECT_FALSE(none.main.enabled);
    EXPECT_EQ(none.main.reason, "open a draft to keep it");

    Screen open = buildScreen(appWith(realState(), "chapters/01-guide.md"));
    EXPECT_TRUE(open.main.enabled);
    EXPECT_EQ(open.main.args, (std::vector<std::string>{"pick", Slug, "1", "guide"}));
    EXPECT_EQ(open.main.confirm, "");
    EXPECT_FALSE(open.keepDraft.enabled);   // the main button keeps it already

    EXPECT_FALSE(buildScreen(appWith(realState(), "chapters/02-guide.md")).main.enabled);
    EXPECT_FALSE(buildScreen(appWith(realState(), "chapters/01.md")).main.enabled);
    EXPECT_FALSE(buildScreen(appWith(realState(), "plan.md")).main.enabled);
}

TEST(WriterScreen, StepsRunAsTheToolSays)
{
    auto state = realState();
    state.next = step("draft", 2, "draft chapter 2", {"draft", Slug, "2"}, false);
    Screen draft = buildScreen(appWith(state));
    EXPECT_EQ(draft.main.label, "Draft chapter 2");
    EXPECT_TRUE(draft.main.enabled);
    EXPECT_EQ(draft.main.args, (std::vector<std::string>{"draft", Slug, "2"}));

    state.next = step("pick", 1, "keep the guide draft of chapter 1", {"pick", Slug, "1", "guide"}, false);
    Screen pick = buildScreen(appWith(state));
    EXPECT_EQ(pick.main.label, "Keep the guide draft of chapter 1");
    EXPECT_TRUE(pick.main.enabled);
    EXPECT_EQ(pick.main.args, (std::vector<std::string>{"pick", Slug, "1", "guide"}));

    state.next = step("mine", 3, "keep your text of chapter 3", {"mine", Slug, "3"}, false);
    EXPECT_EQ(buildScreen(appWith(state)).main.label, "Keep your text of chapter 3");

    state.next = step("stitch", 0, "stitch the article into the site", {"stitch", Slug}, false);
    EXPECT_TRUE(buildScreen(appWith(state)).main.enabled);
}

TEST(WriterScreen, StepsByHand)
{
    auto state = realState();
    state.next = step("write", 2, "write chapters/02.md", {}, true);
    Screen write = buildScreen(appWith(state));
    EXPECT_EQ(write.main.label, "Edit chapters/02.md");
    EXPECT_FALSE(write.main.enabled);
    EXPECT_EQ(write.main.reason, "write the chapter, then keep it");
    EXPECT_EQ(write.chips[2].kind, ChipKind::Author);

    state.next = step("done", 0, "done: commit and deploy the site", {}, false);
    Screen done = buildScreen(appWith(state));
    EXPECT_EQ(done.main.label, "Done: commit and deploy the site");
    EXPECT_FALSE(done.main.enabled);
}

TEST(WriterScreen, KeptStitchedAndSharedAreDone)
{
    auto state = realState();
    for (auto& c : state.chapters)
    {
        c.hasKept = true;
        c.kept = "guide";
    }
    state.published = true;
    state.publishedPath = "/site/src/content/blog/x.md";
    state.posts = 1;
    state.next = step("done", 0, "done", {}, false);
    Screen s = buildScreen(appWith(state));
    for (size_t i = 0; i < s.chips.size(); ++i)
        EXPECT_EQ(s.chips[i].kind, ChipKind::Done) << i;
    EXPECT_EQ(s.chips[1].opens, "chapters/01.md");
    EXPECT_EQ(s.chips[7].opens, "/site/src/content/blog/x.md");
    EXPECT_EQ(s.chips[8].opens, "posts");

    state.next = step("stitch", 0, "stitch", {"stitch", Slug}, false);
    EXPECT_EQ(buildScreen(appWith(state)).chips[7].kind, ChipKind::Todo);
}

TEST(WriterScreen, RunningWinsAndDisablesTheButtons)
{
    auto state = realState();
    state.next = step("draft", 2, "draft chapter 2", {"draft", Slug, "2"}, false);
    AppState app = appWith(state, "chapters/01-guide.md");
    app.busy = true;
    app.runningArgs = {"draft", Slug, "2"};
    Screen s = buildScreen(app);
    EXPECT_EQ(s.chips[2].kind, ChipKind::Running);
    EXPECT_FALSE(s.main.enabled);
    EXPECT_EQ(s.main.reason, "a command is running");
    EXPECT_FALSE(s.keepDraft.enabled);
}

TEST(WriterScreen, KeepingADraftOverTheAuthorsTextAsksFirst)
{
    auto state = realState();
    state.chapters[0].hasKept = true;
    state.chapters[0].kept = "mine";
    state.next = step("draft", 2, "draft chapter 2", {"draft", Slug, "2"}, false);

    Screen mine = buildScreen(appWith(state, "chapters/01-story.md"));
    EXPECT_TRUE(mine.keepDraft.enabled);
    EXPECT_EQ(mine.keepDraft.args, (std::vector<std::string>{"pick", Slug, "1", "story", "--replace"}));
    EXPECT_NE(mine.keepDraft.confirm, "");

    state.chapters[0].kept = "guide";
    state.chapters[0].edited = true;
    EXPECT_NE(buildScreen(appWith(state, "chapters/01-story.md")).keepDraft.confirm, "");

    state.chapters[0].edited = false;
    Screen plain = buildScreen(appWith(state, "chapters/01-story.md"));
    EXPECT_EQ(plain.keepDraft.args, (std::vector<std::string>{"pick", Slug, "1", "story"}));
    EXPECT_EQ(plain.keepDraft.confirm, "");

    EXPECT_FALSE(buildScreen(appWith(state, "chapters/01.md")).keepDraft.enabled);
}

TEST(WriterScreen, AFailedQueryKeepsTheLastState)
{
    AppState app = appWith(realState());
    applyQuery(app, 0, "8 bytes\n\x1b[31m[Error]: plan.md line 3: no chapter\x1b[0m\n");
    ASSERT_TRUE(app.article.has_value());
    EXPECT_EQ(app.article->slug, Slug);
    EXPECT_NE(app.stateError, "");

    std::ifstream in(std::string(WRITER_TEST_DATA) + "/state-real.json");
    std::stringstream text;
    text << in.rdbuf();
    auto changed = Json::parse(text.str());
    changed["title"] = "A new title";
    applyQuery(app, 0, "8 bytes\n" + changed.dump() + "\n");
    EXPECT_EQ(app.article->title, "A new title");
    EXPECT_EQ(app.stateError, "");

    applyQuery(app, 1, changed.dump() + "\n");   // a failing exit, whatever it printed
    EXPECT_NE(app.stateError, "");
}

// A kept chapter whose part of the plan changed says so on its chip
TEST(WriterScreen, PlanChangedOnTheChip)
{
    ArticleState state = realState();
    state.chapters[0].planChanged = true;
    Screen s = buildScreen(appWith(state));
    EXPECT_EQ(s.chips[1].label, "1. plan changed · A benchmark made of thrown-away comparisons");
    EXPECT_EQ(s.chips[2].label.rfind("2. ", 0), 0u);
    EXPECT_EQ(s.chips[2].label.find("plan changed"), std::string::npos);
}
