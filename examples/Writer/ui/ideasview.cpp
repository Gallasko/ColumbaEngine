// The Ideas screen and the articles menu
#include "writerview.h"
#include "common.h"

#include "2D/position.h"
#include "UI/focusable.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#ifdef _WIN32
#include <SDL.h>
#else
#include <SDL2/SDL.h>
#endif

using namespace pg;

namespace writer
{
    using namespace view;

    // ------------------------------------------------------------------------------- ideas, menu, preview

    void WriterSystem::loadIdeas()
    {
        auto result = runner->query({"ideas", "list", "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        auto parsed = json ? parseIdeas(*json) : std::nullopt;
        if (not parsed)
        {
            addLog("ideas: " + lastLineOf(result.out + result.err), LogKind::Failed);
            return;
        }
        ideas = *parsed;
        needsLayout = true;
    }

    // ideas [--again] [--days N] ["a direction"]
    void WriterSystem::scan(bool again)
    {
        std::vector<std::string> args{"ideas"};
        if (again)
            args.push_back("--again");
        const std::string days = fieldText(daysField);
        if (not days.empty())
        {
            const bool whole = days.find_first_not_of("0123456789") == std::string::npos and days.size() < 6;
            if (not whole or std::stoi(days) <= 0)
            {
                addLog("Days: a whole number of days, more than 0 (" + days + ")", LogKind::Failed);
                return;
            }
            args.push_back("--days");
            args.push_back(days);
        }
        const std::string direction = fieldText(directionField);
        if (not direction.empty())
            args.push_back(direction);
        requestRun(args, "");
    }

    void WriterSystem::addIdea()
    {
        const std::string title = fieldText(addField);
        if (title.empty())
        {
            addLog("Add: type the idea's title first", LogKind::Failed);
            return;
        }
        if (runner->busy())
            return;
        requestRun({"idea", title}, "");
        if (auto ent = ecsRef->getEntity(addField))
            ent->get<TextEditorComponent>()->setText("");
    }

    const Idea* WriterSystem::ideaOfArticle() const
    {
        for (const auto& idea : ideas)
            if (not slug.empty() and idea.slug == slug)
                return &idea;
        return nullptr;
    }

    void WriterSystem::layoutIdeas(float y0, float y1)
    {
        painter.rect("ideas.bg", 0.0f, y0, width, y1 - y0, Panel, 1.0f);
        const bool idle = not app.busy;
        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);

        // The controls: Scan, Scan again, Days, Direction; Add on the right
        const float cy = y0 + 12.0f, ch = 30.0f;
        float x = 16.0f;
        button("ideas.scan", x, cy, 80.0f, ch, "Scan", idle, [this]() { scan(false); });
        x += 88.0f;
        button("ideas.again", x, cy, 110.0f, ch, "Scan again", idle, [this]() { scan(true); });
        x += 126.0f;
        painter.text("ideas.days.label", x, cy + (ch - slh) * 0.5f, "Days", Dim, 3.0f, "ui", Painter::SmallScale);
        x += painter.width("Days", "ui", Painter::SmallScale) + 6.0f;
        placeField(daysField, x, cy, 56.0f, ch);
        x += 68.0f;
        painter.text("ideas.direction.label", x, cy + (ch - slh) * 0.5f, "Direction", Dim, 3.0f, "ui", Painter::SmallScale);
        x += painter.width("Direction", "ui", Painter::SmallScale) + 6.0f;
        const float addW = 260.0f;
        const float directionW = std::max(120.0f, width - x - 16.0f - addW - 90.0f - 120.0f);
        placeField(directionField, x, cy, directionW, ch);
        const float ax = width - 16.0f - 80.0f - 8.0f - addW;
        painter.text("ideas.add.label", ax - painter.width("New idea", "ui", Painter::SmallScale) - 6.0f, cy + (ch - slh) * 0.5f, "New idea", Dim, 3.0f, "ui", Painter::SmallScale);
        placeField(addField, ax, cy, addW, ch);
        button("ideas.add", width - 16.0f - 80.0f, cy, 80.0f, ch, "Add", idle, [this]() { addIdea(); });

        // The ideas by status
        const float listTop = y0 + 56.0f;
        painter.rect("ideas.edge", 0.0f, listTop - 6.0f, width, 1.0f, Grey, 1.5f);
        float y = listTop - ideasScroll;
        auto visible = [&](float top, float h) { return top >= listTop and top + h <= y1; };
        const float rowH = lh + slh + 14.0f;
        int row = 0;

        for (const char* status : {"new", "planned", "written", "declined"})
        {
            std::vector<const Idea*> group;
            for (const auto& idea : ideas)
                if (idea.status == status)
                    group.push_back(&idea);
            if (group.empty())
                continue;

            std::string heading = status;
            heading[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(heading[0])));
            if (visible(y, lh + 8.0f))
                painter.text(std::string("ideas.heading.") + status, 16.0f, y + 4.0f, heading + " (" + std::to_string(group.size()) + ")", Dim, 3.0f, "ui-bold");
            y += lh + 12.0f;

            for (const Idea* idea : group)
            {
                const std::string key = "ideas.row." + std::to_string(row++);
                if (visible(y, rowH))
                {
                    const float textW = width - 32.0f - 200.0f;
                    painter.text(key + ".title", 28.0f, y + 2.0f, painter.fit("#" + std::to_string(idea->id) + "  " + idea->title, textW), Ink, 3.0f);
                    painter.text(key + ".question", 28.0f, y + lh + 6.0f, painter.fit(idea->question, textW, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
                    const float bx = width - 16.0f - 90.0f;
                    const std::string id = std::to_string(idea->id);
                    if (idea->status == "new")
                    {
                        button(key + ".plan", bx - 98.0f, y + 4.0f, 90.0f, 28.0f, "Plan", idle, [this, id]() { requestRun({"plan", id}, ""); });
                        button(key + ".decline", bx, y + 4.0f, 90.0f, 28.0f, "Decline", idle, [this, id]() { requestRun({"decline", id}, ""); });
                    }
                    else if (not idea->slug.empty())
                        button(key + ".open", bx, y + 4.0f, 90.0f, 28.0f, "Open", true, [this, target = idea->slug]() {
                            showMode(Mode::Article);
                            openArticle(target);
                        });
                }
                y += rowH;
            }
            y += 6.0f;
        }
        if (ideas.empty() and visible(y, lh))
            painter.text("ideas.none", 16.0f, y + 4.0f, "No idea yet: Scan reads your recent work, or add your own.", Dim, 3.0f);
        ideasContent = y + ideasScroll - listTop;
    }

    void WriterSystem::layoutMenu()
    {
        const float x = 8.0f, w = std::min(620.0f, width - 16.0f);
        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float rowH = lh + slh + 14.0f;
        float y = TopH;
        const float total = rowH * static_cast<float>(articles.size() + 1) + 8.0f;
        painter.rect("menu.edge", x - 1.0f, y - 1.0f, w + 2.0f, total + 2.0f, Grey, 30.0f);
        painter.rect("menu.bg", x, y, w, total, Bar, 30.5f);
        hit(x, y, w, total, []() {});   // a click between the rows keeps the menu open
        y += 4.0f;

        int row = 0;
        for (const auto& a : articles)
        {
            const std::string key = "menu.row." + std::to_string(row++);
            if (a.slug == slug)
                painter.rect(key + ".sel", x, y, w, rowH, Selected, 30.8f);
            painter.text(key + ".title", x + 12.0f, y + 4.0f, painter.fit(a.title, w - 24.0f), a.slug == slug ? Ink : Dim, 31.0f);
            painter.text(key + ".next", x + 12.0f, y + lh + 8.0f, painter.fit("next: " + a.next.label, w - 24.0f, "ui", Painter::SmallScale), Faint, 31.0f, "ui", Painter::SmallScale);
            hit(x, y, w, rowH, [this, target = a.slug]() {
                menuOpen = false;
                showMode(Mode::Article);
                openArticle(target);
            });
            y += rowH;
        }

        const Idea* idea = ideaOfArticle();
        const bool can = idea and not app.busy;
        painter.text("menu.again", x + 12.0f, y + (rowH - lh) * 0.5f, "A new plan beside this one (plan-new.md)", can ? Blue : Faint, 31.0f);
        if (can)
            hit(x, y, w, rowH, [this, id = std::to_string(idea->id)]() {
                menuOpen = false;
                requestRun({"plan", id, "--again"}, "");
            });
    }
}
