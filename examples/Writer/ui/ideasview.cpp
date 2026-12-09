// The home screen's Ideas tab
#include "writerview.h"
#include "common.h"

#include "model/home.h"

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

    // ------------------------------------------------------------------------------- ideas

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
        refreshReading();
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

    // idea "<title>" ["notes"]: kept in the boxes until it is saved
    void WriterSystem::addIdea()
    {
        const std::string title = fieldText(titleField);
        if (title.empty())
        {
            addLog("My idea: type its title first", LogKind::Failed);
            return;
        }
        std::vector<std::string> args{"idea", title};
        auto ent = ecsRef->getEntity(notesField);
        const std::string notes = ent ? ent->get<TextEditorComponent>()->text() : "";
        if (notes.find_first_not_of(" \t\r\n") != std::string::npos)
            args.push_back(notes);
        requestRun(args, "");
    }

    bool WriterSystem::isTextField(_unique_id id) const
    {
        for (_unique_id field : {editorId, daysField, directionField, noteField, titleField, notesField, readInfoField, readNotesField, conversationField, proposalField, consoleInput, figurePathField})
            if (id != 0 and id == field)
                return true;
        return false;
    }

    void WriterSystem::showIdeaFields(bool ideasTab)
    {
        auto show = [this](_unique_id id, bool shown) {
            if (auto ent = ecsRef->getEntity(id))
                ent->get<PositionComponent>()->setVisible(shown);
        };
        show(daysField, ideasTab);
        show(directionField, ideasTab);
        show(titleField, ideasTab and readingId == 0);
        show(notesField, ideasTab and readingId == 0);
        show(readInfoField, ideasTab and readingId != 0);
        show(readNotesField, ideasTab and readingId != 0);
    }

    bool WriterSystem::leaveReadNotes()
    {
        if (readingId == 0 or not readNotesDirty)
            return true;
        if (runner->busy())
        {
            addLog("notes not saved yet: a command is running", LogKind::Err);
            return false;
        }
        saveReadNotes();
        return true;
    }

    const Idea* WriterSystem::readIdeaEntry() const
    {
        for (const auto& i : ideas)
            if (i.id == readingId)
                return &i;
        return nullptr;
    }

    bool WriterSystem::readingStory() const
    {
        const Idea* idea = readIdeaEntry();
        return idea and idea->story and not idea->slug.empty();
    }

    // notes <id> "<text>"; for an idea with a story, its story.md written, then `edited <slug> story.md`
    void WriterSystem::saveReadNotes()
    {
        if (readingId == 0 or not readNotesDirty)
            return;
        auto ent = ecsRef->getEntity(readNotesField);
        if (not ent)
            return;
        if (runner->busy())
        {
            addLog("wait: article " + joined(app.runningArgs) + " is running", LogKind::Err);
            return;
        }
        readNotesDirty = false;
        notesAutosave.saved();
        // Saved as what the panel was filled with, not what the idea has become since
        if (panelStory)
        {
            saveStoryPanel(ent->get<TextEditorComponent>()->text(), false);
            return;
        }
        requestRun({"notes", std::to_string(readingId), ent->get<TextEditorComponent>()->text()}, "");
    }

    bool WriterSystem::saveStoryPanel(const std::string& text, bool now)
    {
        const std::string path = storyPath(paths.writer, panelSlug);
        auto say = [this, now](const std::string& line, LogKind kind) {
            if (now)
                std::cerr << "writer: " << line << std::endl;
            else
                addLog(line, kind);
        };
        if (panelSave(true, panelLoaded, readFile(path)) == PanelSave::Conflict)
        {
            // Changed on disk since the panel was filled: the author's text beside it, the panel
            // shows the file as it is now
            const std::string aside = path.substr(0, path.size() - std::string("story.md").size()) + "story-unsaved.md";
            const bool kept = writeFile(aside, text);
            say("story.md changed on disk while you typed: your text is in " + (kept ? aside : std::string("(could not be written)")) + ", story.md is left as it is", LogKind::Failed);
            readNotesDirty = false;
            if (not now)
                refreshReading();
            return false;
        }
        if (not writeFile(path, text))
        {
            readNotesDirty = true;
            say("story.md could not be written: " + path, LogKind::Failed);
            return false;
        }
        panelLoaded = text;
        if (now)
            runner->query({"edited", panelSlug, "story.md"});
        else
            requestRun({"edited", panelSlug, "story.md"}, "");
        return true;
    }

    bool WriterSystem::readIdea(int id)
    {
        if (id == readingId)
            return true;
        if (not leaveReadNotes())
            return false;
        readingId = id;
        readNotesDirty = false;
        if (auto ent = ecsRef->getEntity(readNotesField))
            ent->get<TextEditorComponent>()->setText("");
        refreshReading();
        showIdeaFields(true);
        typingField = readingId == 0 ? titleField : readNotesField;
        ecsRef->sendEvent(OnFocus{typingField});
        needsLayout = true;
        return true;
    }

    // The idea read, from the ideas as last loaded: its text, and its notes unless changed here
    void WriterSystem::refreshReading()
    {
        if (readingId == 0)
            return;
        const Idea* idea = nullptr;
        for (const auto& i : ideas)
            if (i.id == readingId)
                idea = &i;
        if (not idea)
        {
            readingId = 0;
            readNotesDirty = false;
            showIdeaFields(mode == Mode::Home and tab == Tab::Ideas);
            return;
        }

        std::string info = "# " + idea->title + "\n" + (idea->theme.empty() ? "" : idea->theme + " · ") + idea->status + "\n";
        if (not idea->question.empty())
            info += "\n## Question\n" + idea->question + "\n";
        if (not idea->why.empty())
            info += "\n## Why it is worth an article\n" + idea->why + "\n";
        if (not idea->sources.empty())
        {
            info += "\n## Sources\n";
            for (const auto& source : idea->sources)
                info += "- " + source + "\n";
        }
        if (auto ent = ecsRef->getEntity(readInfoField))
        {
            auto box = ent->get<TextEditorComponent>();
            if (box->text() != info)
                box->setText(info);
        }
        if (auto ent = ecsRef->getEntity(readNotesField))
        {
            auto box = ent->get<TextEditorComponent>();
            // An idea with a story: the panel edits its story.md, as on disk. What it was filled with
            // is kept, so a save goes where the text came from
            if (not readNotesDirty)
            {
                const bool story = readingStory();
                const std::string text = story ? readFile(storyPath(paths.writer, idea->slug)).value_or("") : idea->notes;
                panelStory = story;
                panelSlug = idea->slug;
                panelLoaded = text;
                if (box->text() != text)
                {
                    box->setText(text);
                    if (not story)
                        box->buffer.docEnd(false);      // to add to them
                }
            }
            box->readOnly = not panelStory and not notesEditable(*idea);
        }
    }

    void WriterSystem::layoutIdeas(float y0, float y1)
    {
        listW = std::max(320.0f, std::floor(width * 0.6f));
        painter.rect("ideas.bg", 0.0f, y0, listW, y1 - y0, Panel, 1.0f);
        const bool idle = not app.busy;
        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);

        // Find new ideas, Scan again, Days, Direction (Enter in either finds them too)
        const float cy = y0 + 12.0f, ch = 30.0f;
        float x = 16.0f;
        button("ideas.scan", x, cy, 140.0f, ch, "Find new ideas", idle, [this]() { scan(false); });
        x += 148.0f;
        button("ideas.again", x, cy, 110.0f, ch, "Scan again", idle, [this]() { scan(true); });
        x += 126.0f;
        painter.text("ideas.days.label", x, cy + (ch - slh) * 0.5f, "Days", Dim, 3.0f, "ui", Painter::SmallScale);
        x += painter.width("Days", "ui", Painter::SmallScale) + 6.0f;
        placeField(daysField, x, cy, 56.0f, ch);
        x += 68.0f;
        painter.text("ideas.direction.label", x, cy + (ch - slh) * 0.5f, "Direction", Dim, 3.0f, "ui", Painter::SmallScale);
        x += painter.width("Direction", "ui", Painter::SmallScale) + 6.0f;
        placeField(directionField, x, cy, std::max(80.0f, listW - x - 16.0f), ch);

        // The ideas by status: a heading a group, a row an idea, its buttons on the right
        const float listTop = y0 + 56.0f;
        painter.rect("ideas.edge", 0.0f, listTop - 6.0f, listW, 1.0f, Grey, 2.0f);
        float y = listTop - ideasScroll;
        auto visible = [&](float top, float h) { return top >= listTop and top + h <= y1; };
        const float rowH = lh + slh + 14.0f;
        const float bw = 110.0f;
        int row = 0;

        for (const auto& group : ideas.empty() ? std::vector<IdeaGroup>{} : ideaGroups(ideas))
        {
            if (visible(y, lh + 8.0f))
                painter.text("ideas.heading." + group.status, 16.0f, y + 4.0f, group.heading + " (" + std::to_string(group.ideas.size()) + ")", Dim, 3.0f, "ui-bold");
            y += lh + 12.0f;

            for (const auto& idea : group.ideas)
            {
                const std::string key = "ideas.row." + std::to_string(row++);
                if (visible(y, rowH))
                {
                    const auto actions = ideaActions(idea);
                    if (idea.id == readingId)
                        painter.rect(key + ".sel", 0.0f, y, listW, rowH, Selected, 2.0f);
                    // The row reads the idea; its buttons, placed after, are hit first
                    hit(0.0f, y, listW, rowH, [this, id = idea.id]() { readIdea(id); });
                    const float textW = listW - 44.0f - static_cast<float>(actions.size()) * (bw + 8.0f);
                    painter.text(key + ".title", 28.0f, y + 2.0f, painter.fit(idea.title, textW), Ink, 3.0f);
                    const std::string sub = idea.theme.empty() ? idea.question : idea.theme + (idea.question.empty() ? "" : " · " + idea.question);
                    painter.text(key + ".sub", 28.0f, y + lh + 6.0f, painter.fit(sub, textW, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
                    float bx = listW - 16.0f - static_cast<float>(actions.size()) * (bw + 8.0f) + 8.0f;
                    for (size_t a = 0; a < actions.size(); ++a)
                    {
                        const IdeaAction action = actions[a];
                        const bool can = not action.opens.empty() or idle;
                        button(key + ".b" + std::to_string(a), bx, y + 4.0f, bw, 28.0f, action.label, can, [this, action]() {
                            if (not action.opens.empty())
                                openArticle(action.opens);
                            else if (readingId != 0 and readNotesDirty)
                            {
                                // The notes typed first (a Plan reads them), then the command
                                afterNotes = action.args;
                                saveReadNotes();
                            }
                            else
                                requestRun(action.args, "");
                        });
                        bx += bw + 8.0f;
                    }
                }
                y += rowH;
            }
            y += 6.0f;
        }
        if (ideas.empty() and visible(listTop, lh))
            painter.text("ideas.none", 16.0f, listTop + 4.0f, painter.fit("No ideas yet: Find new ideas, or write your own on the right.", listW - 32.0f), Dim, 4.0f);
        ideasContent = y + ideasScroll - listTop;

        layoutIdeaPanel(listW, y0, y1);
    }

    // The right column: My idea, or the idea read
    void WriterSystem::layoutIdeaPanel(float x0, float y0, float y1)
    {
        painter.rect("idea.bg", x0, y0, width - x0, y1 - y0, Bar, 1.0f);
        painter.rect("idea.edge", x0, y0, 1.0f, y1 - y0, Grey, 2.0f);
        const bool idle = not app.busy;
        const float x = x0 + 16.0f, w = width - x0 - 32.0f;
        const float lh = painter.lineHeight("ui-bold");
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float bh = 30.0f;
        float y = y0 + 12.0f;

        if (readingId == 0)
        {
            painter.text("idea.heading", x, y, "My idea", Ink, 3.0f, "ui-bold");
            y += lh + 10.0f;
            painter.text("idea.title.label", x, y, "Title", Dim, 3.0f, "ui", Painter::SmallScale);
            y += slh + 4.0f;
            placeField(titleField, x, y, w, 30.0f);
            y += 30.0f + 12.0f;
            painter.text("idea.notes.label", x, y, "Notes: who it is for, the question, links, anything you know", Dim, 3.0f, "ui", Painter::SmallScale);
            y += slh + 4.0f;
            const float notesH = std::max(60.0f, y1 - 12.0f - bh - 12.0f - y);
            placeField(notesField, x, y, w, notesH);
            y += notesH + 12.0f;
            button("idea.save", x0 + 16.0f + w - 120.0f, y, 120.0f, bh, "Save idea", idle, [this]() { addIdea(); });
            return;
        }

        // The idea read: its text above, its notes under it
        const Idea* idea = nullptr;
        for (const auto& i : ideas)
            if (i.id == readingId)
                idea = &i;
        const bool story = panelStory;
        const bool editable = idea and (story or notesEditable(*idea));
        const float infoH = std::max(80.0f, (y1 - y0) * 0.45f);
        placeField(readInfoField, x, y, w, infoH);
        y += infoH + 12.0f;
        const std::string label = story ? "Your story (story.md: write under \"The story\", answer the questions; Ctrl+S)"
                                        : editable ? "Your notes (Ctrl+S or Save notes)" : "Your notes (planned: the plan has them now)";
        painter.text("idea.read.label", x, y, painter.fit(label, w, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
        y += slh + 4.0f;
        const float notesH = std::max(50.0f, y1 - 12.0f - bh - 12.0f - y);
        placeField(readNotesField, x, y, w, notesH);
        y += notesH + 12.0f;
        button("idea.close", x0 + 16.0f + w - 100.0f, y, 100.0f, bh, "Close", true, [this]() { readIdea(0); });
        if (editable)
            button("idea.savenotes", x0 + 16.0f + w - 100.0f - 8.0f - 130.0f, y, 130.0f, bh, story ? "Save story" : "Save notes", idle and readNotesDirty, [this]() { saveReadNotes(); });
    }
}
