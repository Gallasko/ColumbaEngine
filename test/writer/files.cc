#include "gtest/gtest.h"

#include "model/console.h"
#include "model/files.h"

#include <filesystem>
#include <fstream>

using namespace writer;
namespace fs = std::filesystem;

namespace
{
    class WriterFiles : public ::testing::Test
    {
    protected:
        fs::path writer;

        void SetUp() override
        {
            writer = fs::temp_directory_path() / ("pg_writer_files_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
            fs::remove_all(writer);
            fs::create_directories(writer / "articles" / "a-b" / "chapters");
            fs::create_directories(writer / "articles" / "a-b" / "code");
        }

        void TearDown() override { fs::remove_all(writer); }

        void put(const fs::path& rel, const std::string& text)
        {
            std::ofstream out(writer / rel, std::ios::binary | std::ios::trunc);
            out << text;
        }

        ArticleState twoChapters() const
        {
            ArticleState state;
            state.slug = "a-b";
            state.title = "A b";
            Chapter one;
            one.n = 1;
            one.title = "One";
            Chapter two;
            two.n = 2;
            two.title = "Two";
            state.chapters = {one, two};
            return state;
        }
    };
}

TEST_F(WriterFiles, ListedFromDiskInOrder)
{
    put("articles/a-b/plan.md", "# A b\n");
    put("articles/a-b/chapters/01.md", "kept");
    put("articles/a-b/chapters/01-guide.md", "g");
    put("articles/a-b/chapters/01-oldvoice.md", "o");     // a voice no longer in voices.md: still listed
    put("articles/a-b/chapters/01-notes.txt", "x");       // not a draft
    put("articles/a-b/code/02.md", "code");
    put("guide.md", "guide");
    put("voices.md", "voices");

    auto files = articleFiles(writer.string(), twoChapters());
    std::vector<std::string> rels;
    for (const auto& f : files)
        rels.push_back(f.rel.empty() ? f.label : f.rel);
    EXPECT_EQ(rels, (std::vector<std::string>{"plan.md", "chapters/01.md", "chapters/01-guide.md", "chapters/01-oldvoice.md", "code/02.md", "guide.md", "voices.md"}));

    EXPECT_EQ(files[0].kind, FileKind::Plan);
    EXPECT_TRUE(files[0].editable);
    EXPECT_EQ(files[1].kind, FileKind::Kept);
    EXPECT_TRUE(files[1].editable);
    EXPECT_EQ(files[1].chapter, 1);
    EXPECT_EQ(files[2].kind, FileKind::Draft);
    EXPECT_FALSE(files[2].editable);
    EXPECT_EQ(files[2].voice, "guide");
    EXPECT_EQ(files[3].voice, "oldvoice");
    EXPECT_EQ(files[4].kind, FileKind::Code);
    EXPECT_EQ(files[4].chapter, 2);
    EXPECT_TRUE(files[4].editable);
    EXPECT_EQ(files[5].kind, FileKind::Writer);
    EXPECT_TRUE(files[5].editable);
    EXPECT_EQ(files[5].path, (writer / "guide.md").string());
    EXPECT_EQ(files[2].path, (writer / "articles/a-b/chapters/01-guide.md").string());
}

TEST_F(WriterFiles, ANewPlanBesideIsListed)
{
    put("articles/a-b/plan.md", "# A b\n");
    put("articles/a-b/plan-new.md", "# A b again\n");
    auto files = articleFiles(writer.string(), twoChapters());
    ASSERT_GE(files.size(), 2u);
    EXPECT_EQ(files[1].rel, "plan-new.md");
    EXPECT_EQ(files[1].kind, FileKind::Plan);
}

TEST_F(WriterFiles, TheArticlesRulesAfterThePlan)
{
    put("articles/a-b/plan.md", "# A b\n");
    put("articles/a-b/plan-new.md", "# A b again\n");
    put("articles/a-b/rules.md", "# Rules for this article\n");
    auto files = articleFiles(writer.string(), twoChapters());
    ASSERT_GE(files.size(), 3u);
    EXPECT_EQ(files[2].rel, "rules.md");
    EXPECT_EQ(files[2].label, "rules.md");
    EXPECT_EQ(files[2].kind, FileKind::Plan);
    EXPECT_TRUE(files[2].editable);
    EXPECT_EQ(liveRel(files[2]), "");
    EXPECT_EQ(editedArgs("a-b", files[2], false), (std::vector<std::string>{"edited", "a-b", "rules.md"}));
}

TEST(WriterFileRules, EditableKinds)
{
    EXPECT_TRUE(isEditable(FileKind::Plan));
    EXPECT_TRUE(isEditable(FileKind::Kept));
    EXPECT_TRUE(isEditable(FileKind::Code));
    EXPECT_TRUE(isEditable(FileKind::Writer));
    EXPECT_FALSE(isEditable(FileKind::Draft));
    EXPECT_FALSE(isEditable(FileKind::Published));
    EXPECT_FALSE(isEditable(FileKind::Posts));
}

TEST(WriterFileRules, DraftParamAndPreviewUrl)
{
    FileEntry draft;
    draft.kind = FileKind::Draft;
    draft.chapter = 1;
    draft.voice = "guide";
    EXPECT_EQ(draftParam(draft), "01-guide");
    FileEntry kept;
    kept.kind = FileKind::Kept;
    kept.chapter = 1;
    EXPECT_EQ(draftParam(kept), "");

    EXPECT_EQ(previewUrl("a-b", ""), "http://localhost:4321/preview/a-b/");
    EXPECT_EQ(previewUrl("a-b", "01-guide"), "http://localhost:4321/preview/a-b/?draft=01-guide");
}

TEST_F(WriterFiles, WriteThenRead)
{
    const std::string path = (writer / "x.md").string();
    ASSERT_TRUE(writeFile(path, "é and\nmore"));
    EXPECT_EQ(readFile(path), std::optional<std::string>("é and\nmore"));
    EXPECT_FALSE(fs::exists(path + ".tmp"));
    EXPECT_FALSE(readFile((writer / "none.md").string()).has_value());
}

TEST(WriterFileRules, DiskVerdict)
{
    EXPECT_EQ(diskVerdict("a", std::string("a"), false), DiskVerdict::Same);
    EXPECT_EQ(diskVerdict("a", std::string("a"), true), DiskVerdict::Same);
    EXPECT_EQ(diskVerdict("a", std::string("b"), false), DiskVerdict::Reload);
    EXPECT_EQ(diskVerdict("a", std::string("b"), true), DiskVerdict::Ask);
    EXPECT_EQ(diskVerdict("a", std::nullopt, false), DiskVerdict::Same);
    EXPECT_EQ(diskVerdict("a", std::nullopt, true), DiskVerdict::Ask);
}

// Final review, Important 2: edits saved while a command ran are not reloaded away when the
// command then rewrites the file: the bar asks, even with nothing unsaved
TEST(WriterFileRules, AFileSavedDuringACommandAsksBeforeReloading)
{
    EXPECT_EQ(diskVerdict("mine", std::string("the command's"), false, true), DiskVerdict::Ask);
    EXPECT_EQ(diskVerdict("mine", std::string("mine"), false, true), DiskVerdict::Same);
    EXPECT_EQ(diskVerdict("mine", std::string("the command's"), false, false), DiskVerdict::Reload);
}

TEST(WriterFileRules, AutosaveTwoSecondsAfterTheLastEdit)
{
    Autosave autosave;
    EXPECT_FALSE(autosave.due(10000.0));
    autosave.edited(1000.0);
    autosave.edited(1500.0);
    EXPECT_FALSE(autosave.due(3499.0));
    EXPECT_TRUE(autosave.due(3500.0));
    autosave.saved();
    EXPECT_FALSE(autosave.due(9000.0));
}

TEST(WriterFileRules, ConfirmQuestions)
{
    ArticleState state;
    state.slug = "a-b";
    Chapter two;
    two.n = 2;
    two.hasCode = true;
    Chapter three;
    three.n = 3;
    state.chapters = {two, three};

    EXPECT_EQ(confirmQuestion({"code", "a-b", "2"}, state), "Find the code again for chapter 2? code/02.md is written anew.");
    EXPECT_EQ(confirmQuestion({"code", "a-b", "3"}, state), "");
    EXPECT_EQ(confirmQuestion({"draft", "a-b", "2"}, state), "");
    EXPECT_EQ(confirmQuestion({"plan", "4", "--again"}, state), "");
}

TEST_F(WriterFiles, WriteMyOwnNeverEmptiesAChapter)
{
    fs::remove_all(writer / "articles" / "a-b" / "chapters");
    const std::string path = writeMyOwn(writer.string(), "a-b", 2);
    EXPECT_EQ(path, (writer / "articles/a-b/chapters/02.md").string());
    EXPECT_EQ(readFile(path), std::optional<std::string>(""));

    put("articles/a-b/chapters/02.md", "my text");
    writeMyOwn(writer.string(), "a-b", 2);
    EXPECT_EQ(readFile(path), std::optional<std::string>("my text"));
}

// A draft asks for the author's instructions first (Redraft says its drafts are written anew there);
// the bar offers the instructions the chapter was last drafted with
TEST(WriterFileRules, DraftInstructions)
{
    ArticleState state;
    state.slug = "a-b";
    Chapter two;
    two.n = 2;
    two.instructions = "Shorter";
    state.chapters = {two};

    EXPECT_EQ(instructionsQuestion({"draft", "a-b", "2"}), "Instructions for chapter 2's drafts (optional)");
    EXPECT_EQ(instructionsQuestion({"draft", "a-b", "2", "--again"}), "Instructions for chapter 2's drafts (optional) · its drafts are written anew");
    EXPECT_EQ(instructionsQuestion({"code", "a-b", "2"}), "");
    EXPECT_EQ(instructionsQuestion({"pick", "a-b", "2", "guide"}), "");

    EXPECT_EQ(lastInstructions({"draft", "a-b", "2", "--again"}, state), "Shorter");
    EXPECT_EQ(lastInstructions({"draft", "a-b", "3"}, state), "");

    EXPECT_EQ(withInstructions({"draft", "a-b", "2", "--again"}, "  Use a table  "), (std::vector<std::string>{"draft", "a-b", "2", "--again", "Use a table"}));
    EXPECT_EQ(withInstructions({"draft", "a-b", "2"}, "   "), (std::vector<std::string>{"draft", "a-b", "2"}));
    // Read as instructions whatever they start with
    EXPECT_EQ(withInstructions({"draft", "a-b", "2"}, "--again"), (std::vector<std::string>{"draft", "a-b", "2", " --again"}));
}

// The preview follows the author's typing through a live copy of the plan or of a chapter
TEST(WriterFileRules, LiveRelOnlyForThePlanAndChapters)
{
    auto entry = [](FileKind kind, const std::string& rel) {
        FileEntry e;
        e.kind = kind;
        e.rel = rel;
        return e;
    };
    EXPECT_EQ(liveRel(entry(FileKind::Plan, "plan.md")), "plan.md");
    EXPECT_EQ(liveRel(entry(FileKind::Plan, "plan-new.md")), "");
    EXPECT_EQ(liveRel(entry(FileKind::Kept, "chapters/01.md")), "chapters/01.md");
    EXPECT_EQ(liveRel(entry(FileKind::Draft, "chapters/01-guide.md")), "");
    EXPECT_EQ(liveRel(entry(FileKind::Code, "code/01.md")), "");
    EXPECT_EQ(liveRel(entry(FileKind::Writer, "")), "");
}

TEST_F(WriterFiles, LiveCopyWrittenAndRemoved)
{
    const std::string dir = (writer / "articles" / "a-b").string();
    ASSERT_TRUE(writeLive(dir, "chapters/01.md", "typed"));
    EXPECT_EQ(readFile(dir + "/.live/chapters/01.md"), std::optional<std::string>("typed"));
    removeLive(dir, "chapters/01.md");
    EXPECT_FALSE(fs::exists(dir + "/.live/chapters/01.md"));
    removeLive(dir, "chapters/01.md");      // nothing there: nothing happens
}

TEST(WriterFileRules, AutosaveWithAShorterDelay)
{
    Autosave live;
    live.delayMs = 300.0;
    live.edited(1000.0);
    EXPECT_FALSE(live.due(1299.0));
    EXPECT_TRUE(live.due(1300.0));
}

// A figure's descriptions are listed under its chapter, to edit (drawn again when saved)
TEST_F(WriterFiles, ListsFigureDescriptions)
{
    ArticleState state = twoChapters();
    Figure f;
    f.id = "01-1";
    f.marker = "m";
    f.candidates = {{1, "bar", "pgscript", {}}, {2, "svg", "claude", {}}};
    state.chapters[0].figures.push_back(f);
    put("articles/a-b/chapters/01.md", "x");
    fs::create_directories(writer / "articles" / "a-b" / "visuals" / "01-1");
    put("articles/a-b/visuals/01-1/1.json", "{}");
    put("articles/a-b/visuals/01-1/2.svg", "<svg/>");
    auto files = articleFiles(writer.string(), state);
    int figures = 0;
    for (const auto& e : files)
        if (e.kind == FileKind::Figure)
        {
            ++figures;
            EXPECT_EQ(e.rel, "visuals/01-1/1.json");
            EXPECT_EQ(e.chapter, 1);
            EXPECT_TRUE(e.editable);
            EXPECT_EQ(editedArgs("a-b", e, false), (std::vector<std::string>{"edited", "a-b", "visuals/01-1/1.json"}));
        }
    EXPECT_EQ(figures, 1);
}
