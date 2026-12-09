#include "gtest/gtest.h"

#include "model/home.h"

using namespace writer;

namespace
{
    Idea ideaOf(int id, const std::string& status, const std::string& slug = "")
    {
        Idea idea;
        idea.id = id;
        idea.title = "Idea " + std::to_string(id);
        idea.status = status;
        idea.slug = slug;
        return idea;
    }

    std::vector<std::string> labels(const std::vector<IdeaAction>& actions)
    {
        std::vector<std::string> out;
        for (const auto& a : actions)
            out.push_back(a.label);
        return out;
    }
}

TEST(WriterHome, IdeaActionsPerStatus)
{
    auto sort = ideaActions(ideaOf(4, "new"));
    EXPECT_EQ(labels(sort), (std::vector<std::string>{"Accept", "Decline"}));
    EXPECT_EQ(sort[0].args, (std::vector<std::string>{"accept", "4"}));
    EXPECT_EQ(sort[1].args, (std::vector<std::string>{"decline", "4"}));

    auto accepted = ideaActions(ideaOf(5, "accepted"));
    EXPECT_EQ(labels(accepted), (std::vector<std::string>{"Story", "Plan", "Decline"}));
    EXPECT_EQ(accepted[0].args, (std::vector<std::string>{"story", "5"}));
    EXPECT_EQ(accepted[1].args, (std::vector<std::string>{"plan", "5"}));

    auto planned = ideaActions(ideaOf(6, "planned", "a-b"));
    EXPECT_EQ(labels(planned), (std::vector<std::string>{"Open", "Plan again", "Story"}));
    EXPECT_EQ(planned[0].opens, "a-b");
    EXPECT_TRUE(planned[0].args.empty());
    EXPECT_EQ(planned[1].args, (std::vector<std::string>{"plan", "6", "--again"}));

    EXPECT_EQ(labels(ideaActions(ideaOf(7, "written", "c-d"))), (std::vector<std::string>{"Open"}));

    auto declined = ideaActions(ideaOf(8, "declined"));
    EXPECT_EQ(labels(declined), (std::vector<std::string>{"Restore"}));
    EXPECT_EQ(declined[0].args, (std::vector<std::string>{"restore", "8"}));

    // Planned or written with no article to open: no Open
    EXPECT_EQ(labels(ideaActions(ideaOf(9, "planned"))), (std::vector<std::string>{"Plan again", "Story"}));
    EXPECT_TRUE(ideaActions(ideaOf(10, "written")).empty());
}

// With a story: Story again in place of Story, run with --again
TEST(WriterHome, IdeaActionsWithStory)
{
    auto accepted = ideaOf(5, "accepted", "a-b");
    accepted.story = true;
    auto actions = ideaActions(accepted);
    EXPECT_EQ(labels(actions), (std::vector<std::string>{"Story again", "Plan", "Decline"}));
    EXPECT_EQ(actions[0].args, (std::vector<std::string>{"story", "5", "--again"}));

    auto planned = ideaOf(6, "planned", "c-d");
    planned.story = true;
    EXPECT_EQ(labels(ideaActions(planned)), (std::vector<std::string>{"Open", "Plan again", "Story again"}));
}

// What a save of the idea panel does: by what the panel was filled with, and never over a story.md
// that changed on disk since
TEST(WriterHome, PanelSave)
{
    EXPECT_EQ(panelSave(false, "notes", std::nullopt), PanelSave::Notes);
    EXPECT_EQ(panelSave(false, "notes", std::string("a story on disk")), PanelSave::Notes);
    EXPECT_EQ(panelSave(true, "the file", std::string("the file")), PanelSave::Story);
    EXPECT_EQ(panelSave(true, "the file", std::string("new bits")), PanelSave::Conflict);
    EXPECT_EQ(panelSave(true, "the file", std::nullopt), PanelSave::Conflict);
}

TEST(WriterHome, StoryPath)
{
    EXPECT_EQ(storyPath("/w", "a-b"), "/w/articles/a-b/story.md");
}

TEST(WriterHome, GroupsInOrder)
{
    auto groups = ideaGroups({ideaOf(1, "declined"), ideaOf(2, "new"), ideaOf(3, "odd"), ideaOf(4, "accepted"), ideaOf(5, "new")});
    ASSERT_EQ(groups.size(), 5u);
    std::vector<std::string> headings;
    for (const auto& g : groups)
        headings.push_back(g.heading);
    EXPECT_EQ(headings, (std::vector<std::string>{"To sort", "Accepted", "Planned", "Written", "Declined"}));
    EXPECT_EQ(groups[0].status, "new");
    ASSERT_EQ(groups[0].ideas.size(), 3u);      // 2, 3 (an unknown status is to sort), 5: in the order given
    EXPECT_EQ(groups[0].ideas[0].id, 2);
    EXPECT_EQ(groups[0].ideas[1].id, 3);
    EXPECT_EQ(groups[0].ideas[2].id, 5);
    EXPECT_EQ(groups[1].ideas.size(), 1u);
    EXPECT_TRUE(groups[2].ideas.empty());
    EXPECT_EQ(groups[4].ideas[0].id, 1);
}

TEST(WriterHome, ArticleRowText)
{
    ArticleEntry a;
    a.chapters = 6;
    a.kept = 3;
    a.next.label = "draft chapter 4";
    EXPECT_EQ(articleRowText(a), "3/6 kept · next: draft chapter 4");
    a.published = true;
    EXPECT_EQ(articleRowText(a), "3/6 kept · next: draft chapter 4 · published");
    ArticleEntry broken;
    broken.next.label = "plan.md cannot be read";
    EXPECT_EQ(articleRowText(broken), "no chapters · next: plan.md cannot be read");
}

TEST(WriterHome, NotesEditable)
{
    EXPECT_TRUE(notesEditable(ideaOf(1, "new")));
    EXPECT_TRUE(notesEditable(ideaOf(1, "accepted")));
    EXPECT_FALSE(notesEditable(ideaOf(1, "planned")));
    EXPECT_FALSE(notesEditable(ideaOf(1, "written")));
    EXPECT_FALSE(notesEditable(ideaOf(1, "declined")));
}
