#include "home.h"

namespace writer
{
    std::vector<IdeaAction> ideaActions(const Idea& idea)
    {
        const std::string id = std::to_string(idea.id);
        std::vector<IdeaAction> actions;
        if (idea.status == "accepted")
        {
            actions.push_back({"Plan", {"plan", id}, ""});
            actions.push_back({"Decline", {"decline", id}, ""});
        }
        else if (idea.status == "planned" or idea.status == "written")
        {
            if (not idea.slug.empty())
                actions.push_back({"Open", {}, idea.slug});
            if (idea.status == "planned")
                actions.push_back({"Plan again", {"plan", id, "--again"}, ""});
        }
        else if (idea.status == "declined")
            actions.push_back({"Restore", {"restore", id}, ""});
        else
        {
            actions.push_back({"Accept", {"accept", id}, ""});
            actions.push_back({"Decline", {"decline", id}, ""});
        }
        return actions;
    }

    std::vector<IdeaGroup> ideaGroups(const std::vector<Idea>& ideas)
    {
        std::vector<IdeaGroup> groups{{"new", "To sort", {}}, {"accepted", "Accepted", {}}, {"planned", "Planned", {}},
                                      {"written", "Written", {}}, {"declined", "Declined", {}}};
        for (const auto& idea : ideas)
        {
            IdeaGroup* home = &groups[0];
            for (auto& group : groups)
                if (group.status == idea.status)
                    home = &group;
            home->ideas.push_back(idea);
        }
        return groups;
    }

    std::string articleRowText(const ArticleEntry& article)
    {
        std::string text = article.chapters > 0 ? std::to_string(article.kept) + "/" + std::to_string(article.chapters) + " kept" : "no chapters";
        text += " · next: " + article.next.label;
        if (article.published)
            text += " · published";
        return text;
    }

    bool notesEditable(const Idea& idea)
    {
        return idea.status == "new" or idea.status == "accepted";
    }
}
