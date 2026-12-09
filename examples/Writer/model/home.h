#pragma once

#include "state.h"

#include <optional>
#include <string>
#include <vector>

// The home screen: the articles' rows, the ideas by status and what can be done to each
namespace writer
{
    // A button on an idea: a command to run, or an article to open (opens: its slug)
    struct IdeaAction
    {
        std::string label;
        std::vector<std::string> args;
        std::string opens;
    };

    // new: Accept, Decline; accepted: Story, Plan, Decline; planned: Open, Plan again, Story;
    // written: Open; declined: Restore. Open only when the idea has its article's slug; Story
    // again (story --again) once the idea has a story
    std::vector<IdeaAction> ideaActions(const Idea& idea);

    struct IdeaGroup
    {
        std::string status, heading;
        std::vector<Idea> ideas;
    };

    // The five groups, always, in order: To sort (new, and any status not known), Accepted, Planned,
    // Written, Declined; the ideas in the order given
    std::vector<IdeaGroup> ideaGroups(const std::vector<Idea>& ideas);

    // "3/6 kept · next: draft chapter 4", " · published" after it when published
    std::string articleRowText(const ArticleEntry& article);

    // An idea's story.md: <writer>/articles/<slug>/story.md
    std::string storyPath(const std::string& writerDir, const std::string& slug);

    // What saving the idea panel does: send the notes when it was filled with them; write story.md
    // when it was filled with that file and the file on disk is still what it was filled with;
    // otherwise a conflict (`story --again` or another editor changed it): never written over
    enum class PanelSave { Notes, Story, Conflict };
    PanelSave panelSave(bool filledWithStory, const std::string& loaded, const std::optional<std::string>& onDisk);

    // Until it is planned, an idea's notes can change
    bool notesEditable(const Idea& idea);
}
