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

    WriterSystem::WriterSystem(WriterPaths paths, float width, float height) : paths(std::move(paths)), width(width), height(height)
    {
    }

    double WriterSystem::nowMs() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    TextEditorComponent* WriterSystem::editor()
    {
        auto ent = ecsRef->getEntity(editorId);
        return ent ? static_cast<TextEditorComponent*>(ent->get<TextEditorComponent>()) : nullptr;
    }

    void WriterSystem::init()
    {
        painter = Painter(ecsRef);
        runner = std::make_unique<CommandRunner>(
            std::vector<std::string>{paths.engine + "/release/PgCompilerBootstrap", paths.engine + "/tools/writer/article.pg"},
            std::vector<std::pair<std::string, std::string>>{{"ARTICLE_SITE", paths.site}});
        preview = std::make_unique<PreviewLauncher>(paths.site);

        liveMirror.delayMs = 300.0;

        auto made = makeTextEditor(ecsRef, FilesW, TopH + StripH, width - FilesW, height - TopH - StripH - StatusH - LogH, "");
        made.get<PositionComponent>()->setZ(10.0f);
        editorId = made.entity.id;

        // The Ideas screen's fields and the draft instructions: one line each, hidden until shown
        for (_unique_id* field : {&daysField, &directionField, &titleField, &noteField})
        {
            auto f = makeTextEditor(ecsRef, 0.0f, 0.0f, 100.0f, 30.0f, "");
            f.get<PositionComponent>()->setZ(10.0f);
            f.get<PositionComponent>()->setVisible(false);
            f.get<TextEditorComponent>()->singleLine = true;
            f.get<TextEditorComponent>()->showLineNumbers = false;
            *field = f.entity.id;
        }
        // The notes boxes and the idea read: several lines, wrapped
        for (_unique_id* field : {&notesField, &readInfoField, &readNotesField})
        {
            auto f = makeTextEditor(ecsRef, 0.0f, 0.0f, 100.0f, 100.0f, "");
            f.get<PositionComponent>()->setZ(10.0f);
            f.get<PositionComponent>()->setVisible(false);
            f.get<TextEditorComponent>()->showLineNumbers = false;
            *field = f.entity.id;
        }
        if (auto ent = ecsRef->getEntity(readInfoField))
            ent->get<TextEditorComponent>()->readOnly = true;

        // The Figures card's path, one line
        {
            auto f = makeTextEditor(ecsRef, 0.0f, 0.0f, 100.0f, 30.0f, "");
            f.get<PositionComponent>()->setZ(10.0f);
            f.get<PositionComponent>()->setVisible(false);
            f.get<TextEditorComponent>()->singleLine = true;
            f.get<TextEditorComponent>()->showLineNumbers = false;
            figurePathField = f.entity.id;
        }

        // The console: the conversation and the proposal read-only, the request sent by Enter
        for (_unique_id* field : {&conversationField, &proposalField, &consoleInput})
        {
            auto f = makeTextEditor(ecsRef, 0.0f, 0.0f, 100.0f, 100.0f, "");
            f.get<PositionComponent>()->setZ(10.0f);
            f.get<PositionComponent>()->setVisible(false);
            f.get<TextEditorComponent>()->showLineNumbers = false;
            f.get<TextEditorComponent>()->readOnly = field != &consoleInput;
            f.get<TextEditorComponent>()->submitOnEnter = field == &consoleInput;
            *field = f.entity.id;
        }

        addLog("engine " + paths.engine + " · site " + paths.site, LogKind::Plain);
    }

    // ------------------------------------------------------------------------------- the frame

    void WriterSystem::execute()
    {
        if (not started)
        {
            started = true;
            loadArticles();
            loadIdeas();
            showScreen(Mode::Home, Tab::Articles);
            // WRITER_ARTICLE=<slug> opens that article at once (for checks by script)
            if (const char* chosen = std::getenv("WRITER_ARTICLE"))
                for (const auto& a : articles)
                    if (a.slug == chosen)
                        openArticle(a.slug);
        }

        if (refocus and typingField != 0)
        {
            refocus = false;
            ecsRef->sendEvent(OnFocus{typingField});
        }

        for (auto& event : runner->poll())
        {
            if (event.kind == RunnerEvent::Line)
            {
                // The VM's banner and blank lines say nothing to the author
                if (event.text.find_first_not_of(" \t") == std::string::npos or event.text.find("bytes per Value on this platform") != std::string::npos)
                    continue;
                // A console turn's answer for the app: the console shows it
                if (event.text.rfind("{\"reply\":", 0) == 0)
                    continue;
                addLog(event.text, event.isErr ? LogKind::Err : LogKind::Plain);
            }
            else
                onFinished(event);
        }
        for (auto& line : preview->poll())
            addLog(line, LogKind::Plain);

        const double now = nowMs();
        if (autosave.due(now) and not diskBar)
            save();
        // A figure's description saved: drawn again (never from inside save, which runs before commands)
        if (not drawAfterSave.empty() and not runner->busy())
        {
            const std::string id = drawAfterSave;
            drawAfterSave.clear();
            requestRun({"visual-draw", slug, id}, "");
        }
        // The preview shows what the author types, before it is saved
        if (liveMirror.due(now))
        {
            liveMirror.saved();
            if (auto e = editor(); e and hasOpen and e->dirty() and not liveRel(open).empty())
                writeLive(articleDir(), liveRel(open), e->text());
        }
        // The read idea's notes, sent when idle 2 s after the last change
        if (notesAutosave.due(now) and not runner->busy())
        {
            notesAutosave.saved();
            saveReadNotes();
        }
        if (now - lastDiskCheck >= 1000.0)
        {
            lastDiskCheck = now;
            checkDisk();
        }

        if (auto e = editor())
        {
            if (e->buffer.cursor().line != cursorLine)
            {
                cursorLine = e->buffer.cursor().line;
                needsLayout = true;
            }
            // The console says what a request is about: the selection as it changes
            const auto selection = e->buffer.hasSelection() ? e->buffer.selection() : std::pair{e->buffer.cursor(), e->buffer.cursor()};
            if (selection != lastSelection)
            {
                lastSelection = selection;
                if (mode == Mode::Article)
                    needsLayout = true;
            }
        }

        if (needsLayout)
            layout();
    }

    void WriterSystem::onShutdown()
    {
        // The read idea's unsent notes, sent now (the window waits for it); its story, written
        if (readingId != 0 and readNotesDirty and readingStory())
        {
            const Idea* idea = readIdeaEntry();
            if (auto ent = ecsRef->getEntity(readNotesField); ent and writeFile(storyPath(paths.writer, idea->slug), ent->get<TextEditorComponent>()->text()))
                runner->query({"edited", idea->slug, "story.md"});
            else
                std::cerr << "writer: the story of idea " << readingId << " could not be saved" << std::endl;
        }
        else if (readingId != 0 and readNotesDirty)
            if (auto ent = ecsRef->getEntity(readNotesField))
            {
                auto result = runner->query({"notes", std::to_string(readingId), ent->get<TextEditorComponent>()->text()});
                if (commandFailed(result.code, result.out))
                    std::cerr << "writer: the notes of idea " << readingId << " could not be saved: " << lastLineOf(result.out + result.err) << std::endl;
            }

        auto e = editor();
        if (not e or not hasOpen or not open.editable or not e->dirty())
            return;
        // The preview's copy of the unsaved text goes with the window: saved now, or kept beside
        if (not liveRel(open).empty())
            removeLive(articleDir(), liveRel(open));
        if (save())
            return;
        // Changed on disk while it was edited: the author's text kept beside it
        const std::string kept = open.path + ".unsaved";
        if (writeFile(kept, e->text()))
            std::cerr << "writer: " << open.path << " changed on disk; your unsaved text is in " << kept << std::endl;
        else
            std::cerr << "writer: could not save your text of " << open.path << std::endl;
    }

    // ------------------------------------------------------------------------------- commands

    void WriterSystem::requestRun(const std::vector<std::string>& args, const std::string& question)
    {
        if (args.empty())
            return;
        if (runner->busy())
        {
            addLog("wait: article " + joined(app.runningArgs) + " is running", LogKind::Err);
            return;
        }
        if (const std::string question = instructionsQuestion(args); not question.empty())
        {
            confirm.reset();
            instructions = Confirm{question, args};
            if (auto ent = ecsRef->getEntity(noteField))
            {
                // The last instructions offered again, the cursor after them to add or change them
                auto field = ent->get<TextEditorComponent>();
                field->setText(app.article ? lastInstructions(args, *app.article) : "");
                field->buffer.docEnd(false);
                ent->get<PositionComponent>()->setVisible(true);
            }
            ecsRef->sendEvent(OnFocus{noteField});
            needsLayout = true;
            return;
        }
        const std::string ask = not question.empty() ? question : (app.article ? confirmQuestion(args, *app.article) : "");
        if (not ask.empty())
        {
            confirm = Confirm{ask, args};
            needsLayout = true;
            return;
        }
        run(args);
    }

    void WriterSystem::startDraft()
    {
        if (not instructions)
            return;
        const auto args = withInstructions(instructions->args, fieldText(noteField));
        closeInstructions();
        run(args);
    }

    void WriterSystem::closeInstructions()
    {
        if (not instructions)
            return;
        instructions.reset();
        if (auto ent = ecsRef->getEntity(noteField))
            ent->get<PositionComponent>()->setVisible(false);
        ecsRef->sendEvent(OnFocus{editorId});
        needsLayout = true;
    }

    void WriterSystem::run(const std::vector<std::string>& args)
    {
        if (not save())
            return;
        if (not runner->start(args))
        {
            addLog("a command is running", LogKind::Err);
            return;
        }
        app.busy = true;
        app.runningArgs = args;
        addLog("article " + joined(args), LogKind::Command);
        needsLayout = true;
    }

    void WriterSystem::onFinished(const RunnerEvent& event)
    {
        app.busy = false;
        app.runningArgs.clear();
        if (event.failed)
        {
            const std::string why = lastLineOf(event.output);
            addLog("failed: article " + joined(event.args) + (why.empty() ? "" : " — " + why) + " (exit " + std::to_string(event.code) + ")", LogKind::Failed);
        }
        else
            addLog("done: article " + joined(event.args), LogKind::Done);

        const std::string& command = event.args.empty() ? std::string() : event.args[0];
        // My idea saved: its boxes emptied (kept when it failed, to try again)
        if (command == "idea" and not event.failed)
            for (_unique_id field : {titleField, notesField})
                if (auto ent = ecsRef->getEntity(field))
                    ent->get<TextEditorComponent>()->setText("");
        // Notes refused: kept in the box, unsaved, rather than replaced by the old ones
        if (command == "notes" and event.failed and event.args.size() >= 2 and std::to_string(readingId) == event.args[1])
            readNotesDirty = true;
        // The console's turns and proposals: shown as the history now has them; a failed request
        // goes back to the input to try again
        if (command == "ask" or command == "apply" or command == "reject" or command == "converse" or command == "fits")
            loadConversation();
        // A file taken as a figure: its path box emptied
        if (command == "visual-file" and not event.failed)
            if (auto ent = ecsRef->getEntity(figurePathField))
                ent->get<TextEditorComponent>()->setText("");
        if (command == "ask" and event.failed and fieldText(consoleInput).find_first_not_of(" \t\r\n") == std::string::npos)
            if (auto ent = ecsRef->getEntity(consoleInput))
                ent->get<TextEditorComponent>()->setText(lastRequest);
        if (command == "ideas" or command == "idea" or command == "decline" or command == "plan" or command == "accept" or command == "restore" or command == "notes" or command == "story")
        {
            loadIdeas();
            reloadArticles();
            if (command == "plan" and not event.failed and event.args.size() >= 2)
                for (const auto& idea : ideas)
                    if (std::to_string(idea.id) == event.args[1] and not idea.slug.empty())
                    {
                        openArticle(idea.slug);
                        return;
                    }
        }

        refreshState();

        // Open what the step made: the kept chapter after a pick or mine, the first draft after a draft
        if (not event.failed and event.args.size() >= 3 and event.args[1] == slug and app.article)
        {
            const std::string& command = event.args[0];
            const int n = std::atoi(event.args[2].c_str());
            if (command == "pick" or command == "mine")
                openRel("chapters/" + twoDigits(n) + ".md");
            else if (command == "draft")
                for (const auto& c : app.article->chapters)
                    if (c.n == n and not c.drafts.empty() and app.openPath.rfind("chapters/" + twoDigits(n) + "-", 0) != 0)
                        openRel("chapters/" + twoDigits(n) + "-" + c.drafts[0] + ".md");
        }
        checkDisk();
        // What the command wrote has been compared: later changes are other programs'
        savedDuringCommand = false;
        needsLayout = true;

        // A command that waited for the notes (or the story) to be saved: run now that they are
        const bool storySaved = command == "edited" and event.args.size() >= 3 and event.args[2] == "story.md";
        if ((command == "notes" or storySaved) and not afterNotes.empty())
        {
            auto next = afterNotes;
            afterNotes.clear();
            if (event.failed)
                addLog("not run: article " + joined(next) + " (the notes were not saved)", LogKind::Failed);
            else
                requestRun(next, "");
        }
    }

    void WriterSystem::addLog(const std::string& text, LogKind kind)
    {
        log.push_back({text, kind});
        while (log.size() > LogKept)
            log.pop_front();
        needsLayout = true;
    }

    // ------------------------------------------------------------------------------- input

    void WriterSystem::onEvent(const OnMouseClick& event)
    {
        if (event.button != SDL_BUTTON_LEFT)
            return;
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
        {
            if (inside(event.pos.x, event.pos.y, it->x, it->y, it->w, it->h))
            {
                auto action = it->action;     // the action may lay out again, replacing hits
                action();
                needsLayout = true;
                return;
            }
        }
    }

    void WriterSystem::onEvent(const OnMouseMove& event)
    {
        mouseX = event.pos.x;
        mouseY = event.pos.y;
        const bool overTitle = inside(mouseX, mouseY, 0.0f, 0.0f, width * 0.5f, TopH);
        if (overTitle != hoverTitle)
        {
            hoverTitle = overTitle;
            needsLayout = true;
        }
    }

    void WriterSystem::onEvent(const OnFocus& event)
    {
        // Given back on the next frame: sent from here, it reaches the focus system before the
        // window's own focus does
        refocus = not isTextField(event.id);
        if (not refocus)
            typingField = event.id;
    }

    void WriterSystem::onEvent(const OnSDLMouseWheel& event)
    {
        if (mode == Mode::Home)
        {
            const float step = static_cast<float>(event.y) * 40.0f;
            if (tab == Tab::Ideas)
            {
                if (mouseX >= listW)
                    return;     // the right column's boxes scroll themselves
                const float visible = height - TopH - LogH - 56.0f;
                ideasScroll = std::clamp(ideasScroll - step, 0.0f, std::max(0.0f, ideasContent - visible + 16.0f));
            }
            else
            {
                const float visible = height - TopH - LogH;
                articlesScroll = std::clamp(articlesScroll - step, 0.0f, std::max(0.0f, articlesContent - visible + 16.0f));
            }
            needsLayout = true;
            return;
        }
        if (inside(mouseX, mouseY, width - ConsoleW, outlineTop, ConsoleW, outlineBottom - outlineTop))
        {
            outlineScroll = std::clamp(outlineScroll - static_cast<float>(event.y) * 40.0f, 0.0f, std::max(0.0f, outlineContent - (outlineBottom - outlineTop)));
            needsLayout = true;
            return;
        }
        if (not inside(mouseX, mouseY, 0.0f, TopH + StripH, FilesW, height - TopH - StripH - LogH))
            return;
        const float visible = height - TopH - StripH - LogH;
        filesScroll = std::clamp(filesScroll - static_cast<float>(event.y) * 40.0f, 0.0f, std::max(0.0f, filesContent - visible + 16.0f));
        needsLayout = true;
    }

    void WriterSystem::onEvent(const ResizeEvent& event)
    {
        width = event.width;
        height = event.height;
        needsLayout = true;
    }

    void WriterSystem::onEvent(const TextEditorChanged& event)
    {
        if (event.id == readNotesField)
        {
            readNotesDirty = true;      // Save notes lights up
            notesAutosave.edited(nowMs());
            needsLayout = true;
            return;
        }
        if (event.id != editorId)
            return;
        autosave.edited(nowMs());
        if (hasOpen and not liveRel(open).empty())
            liveMirror.edited(nowMs());
        if (auto e = editor())
            markers = countMarkers(e->text());
        needsLayout = true;
    }

    void WriterSystem::onEvent(const TextEditorSaveRequested& event)
    {
        if (event.id == editorId)
            save();
        else if (event.id == readNotesField)
            saveReadNotes();
        else if (event.id == titleField or event.id == notesField)
            addIdea();
    }

    void WriterSystem::onEvent(const TextEditorSubmitted& event)
    {
        if (event.id == consoleInput)
            sendAsk();
        else if (event.id == noteField)
            startDraft();
        else if (event.id == titleField)
            ecsRef->sendEvent(OnFocus{notesField});     // the title, then its notes
        else if (event.id == directionField or event.id == daysField)
            scan(false);
    }

    // ------------------------------------------------------------------------------- drawing

    void WriterSystem::button(const std::string& key, float x, float y, float w, float h, const std::string& label, bool enabled, std::function<void()> action, float z)
    {
        painter.rect(key + ".bg", x, y, w, h, enabled ? Blue : Grey, z);
        const std::string shown = painter.fit(label, w - 16.0f);
        const float lh = painter.lineHeight();
        painter.text(key + ".label", x + (w - painter.width(shown)) * 0.5f, y + (h - lh) * 0.5f, shown, enabled ? Ink : Dim, z + 1.0f);
        if (enabled)
            hit(x, y, w, h, std::move(action));
    }

    void WriterSystem::link(const std::string& key, float x, float y, const std::string& label, bool enabled, std::function<void()> action, float* advance)
    {
        const float w = painter.width(label, "ui", Painter::SmallScale);
        painter.text(key, x, y, label, enabled ? Blue : Faint, 3.0f, "ui", Painter::SmallScale);
        if (enabled)
            hit(x, y - 2.0f, w, painter.lineHeight("ui", Painter::SmallScale) + 4.0f, std::move(action));
        if (advance)
            *advance = w + 12.0f;
    }

    void WriterSystem::layout()
    {
        needsLayout = false;
        painter.begin();
        hits.clear();

        painter.rect("window", 0.0f, 0.0f, width, height, Background, 0.0f);
        layoutTop(0.0f, TopH);
        if (mode == Mode::Article)
        {
            layoutStrip(TopH, StripH);
            const float y0 = TopH + StripH;
            const float y1 = std::max(y0 + 80.0f, height - LogH);
            layoutFiles(y0, y1);
            layoutEditor(y0, y1);
            layoutOutline(width - ConsoleW, y0, y1);
            layoutConsole(width - ConsoleW, outlineBottom, y1);
            layoutLog(y1, height);
        }
        else
        {
            const float y1 = std::max(TopH + 80.0f, height - LogH);
            layoutHome(TopH, y1);
            layoutLog(y1, height);
        }

        if (not painter.end())
            needsLayout = true;
    }

    void WriterSystem::layoutTop(float y, float h)
    {
        painter.rect("top.bg", 0.0f, y, width, h, Bar, 1.0f);
        const float lh = painter.lineHeight("ui-bold");
        const float bw = 110.0f, bh = 28.0f, by = y + (h - bh) * 0.5f;

        if (mode == Mode::Home)
        {
            // The app's name, then the two tabs (the open one lit)
            painter.text("top.title", 16.0f, y + (h - lh) * 0.5f, "Writer", Ink, 3.0f, "ui-bold");
            float x = 16.0f + painter.width("Writer", "ui-bold") + 32.0f;
            for (const auto& [which, label] : {std::pair{Tab::Articles, "Articles"}, std::pair{Tab::Ideas, "Ideas"}})
            {
                const bool lit = tab == which;
                const std::string key = std::string("top.tab.") + label;
                painter.rect(key + ".bg", x, by, bw, bh, lit ? Selected : Bar, 2.0f);
                if (lit)
                    painter.rect(key + ".line", x, by + bh - 2.0f, bw, 2.0f, Blue, 3.0f);
                const float tlh = painter.lineHeight();
                painter.text(key + ".label", x + (bw - painter.width(label)) * 0.5f, by + (bh - tlh) * 0.5f, label, lit ? Ink : Dim, 3.0f);
                hit(x, by, bw, bh, [this, which = which]() { showScreen(Mode::Home, which); });
                x += bw + 8.0f;
            }
            return;
        }

        // An article: Home, its title (the engine and the site in the status line while hovered), Preview
        button("top.home", 16.0f, by, 80.0f, bh, "Home", true, [this]() { showScreen(Mode::Home, Tab::Articles); });
        const float tx = 16.0f + 80.0f + 16.0f;
        const std::string title = app.article ? app.article->title : slug;
        painter.text("top.title", tx, y + (h - lh) * 0.5f, painter.fit(title, width - tx - bw - 32.0f, "ui-bold"), Ink, 3.0f, "ui-bold");
        button("top.preview", width - 16.0f - bw, by, bw, bh, "Preview", app.article.has_value(), [this]() { openPreview(); });
    }

    void WriterSystem::layoutLog(float y0, float y1)
    {
        painter.rect("log.bg", 0.0f, y0, width, y1 - y0, Background, 1.0f);
        painter.rect("log.edge", 0.0f, y0, width, 1.0f, Grey, 2.0f);
        const float lh = painter.lineHeight("ui", Painter::SmallScale) + 3.0f;
        const size_t shown = std::min(LogShown, log.size());
        float y = y0 + 8.0f;
        for (size_t i = log.size() - shown; i < log.size(); ++i)
        {
            const LogLine& line = log[i];
            Colour ink = Dim;
            switch (line.kind)
            {
                case LogKind::Plain: ink = Dim; break;
                case LogKind::Err: ink = Red; break;
                case LogKind::Command: ink = Blue; break;
                case LogKind::Done: ink = Green; break;
                case LogKind::Failed: ink = Red; break;
            }
            const std::string key = "log." + std::to_string(i - (log.size() - shown));
            painter.text(key, 16.0f, y, painter.fit(line.text, width - 32.0f, "ui", Painter::SmallScale), ink, 3.0f, "ui", Painter::SmallScale);
            y += lh;
        }
    }

    void WriterSystem::reloadArticles()
    {
        auto result = runner->query({"articles", "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        if (auto parsed = json ? parseArticles(*json) : std::nullopt)
            articles = *parsed;
        needsLayout = true;
    }

    bool WriterSystem::showScreen(Mode next, Tab nextTab)
    {
        if (not save())
            return false;
        // Leaving the Ideas tab sends the notes of the idea read
        if (mode == Mode::Home and tab == Tab::Ideas and not (next == Mode::Home and nextTab == Tab::Ideas) and not leaveReadNotes())
            return false;
        closeInstructions();
        mode = next;
        tab = nextTab;
        const bool article = mode == Mode::Article;
        const bool ideasTab = mode == Mode::Home and tab == Tab::Ideas;
        if (auto ent = ecsRef->getEntity(editorId))
            ent->get<PositionComponent>()->setVisible(article);
        showIdeaFields(ideasTab);
        showConsoleFields(article);
        // A hidden editor still takes the keys it is given: on the Articles tab nothing does
        typingField = article ? editorId : (ideasTab ? (readingId == 0 ? titleField : readNotesField) : 0);
        ecsRef->sendEvent(OnFocus{typingField});
        if (ideasTab)
            loadIdeas();
        else if (not article)
            reloadArticles();
        needsLayout = true;
        return true;
    }

    std::string WriterSystem::fieldText(_unique_id id)
    {
        auto ent = ecsRef->getEntity(id);
        if (not ent or not ent->has<TextEditorComponent>())
            return "";
        std::string text = ent->get<TextEditorComponent>()->text();
        const size_t first = text.find_first_not_of(" \t");
        if (first == std::string::npos)
            return "";
        return text.substr(first, text.find_last_not_of(" \t") - first + 1);
    }

    void WriterSystem::placeField(_unique_id id, float x, float y, float w, float h)
    {
        auto ent = ecsRef->getEntity(id);
        if (not ent)
            return;
        auto pos = ent->get<PositionComponent>();
        if (pos->x != x) pos->setX(x);
        if (pos->y != y) pos->setY(y);
        if (pos->width != w) pos->setWidth(w);
        if (pos->height != h) pos->setHeight(h);
        painter.rect("field.edge." + std::to_string(id), x - 1.0f, y - 1.0f, w + 2.0f, h + 2.0f, Grey, 9.0f);
        // A click focuses it, through the app as well as the widget (a script's clicks too)
        hit(x, y, w, h, [this, id]() { ecsRef->sendEvent(OnFocus{id}); });
    }

}
