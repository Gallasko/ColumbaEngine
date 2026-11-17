#include "writerview.h"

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
    namespace
    {
        const Colour Background{24.0f, 26.0f, 31.0f, 255.0f};
        const Colour Panel{30.0f, 33.0f, 40.0f, 255.0f};
        const Colour Bar{36.0f, 40.0f, 48.0f, 255.0f};
        const Colour Ink{222.0f, 225.0f, 230.0f, 255.0f};
        const Colour Dim{140.0f, 147.0f, 158.0f, 255.0f};
        const Colour Faint{96.0f, 102.0f, 112.0f, 255.0f};
        const Colour Green{46.0f, 160.0f, 67.0f, 255.0f};
        const Colour Amber{214.0f, 158.0f, 46.0f, 255.0f};
        const Colour AmberDark{74.0f, 56.0f, 18.0f, 255.0f};
        const Colour Blue{56.0f, 132.0f, 244.0f, 255.0f};
        const Colour Grey{62.0f, 67.0f, 77.0f, 255.0f};
        const Colour Red{240.0f, 96.0f, 88.0f, 255.0f};
        const Colour Selected{48.0f, 56.0f, 72.0f, 255.0f};

        std::string joined(const std::vector<std::string>& args)
        {
            std::string out;
            for (const auto& a : args)
                out += (out.empty() ? "" : " ") + (a.find(' ') != std::string::npos ? "\"" + a + "\"" : a);
            return out;
        }

        std::string lastLineOf(const std::string& output)
        {
            const std::string text = stripAnsi(output);
            size_t end = text.size();
            while (end > 0)
            {
                size_t start = text.rfind('\n', end - 1);
                start = start == std::string::npos ? 0 : start + 1;
                std::string line = text.substr(start, end - start);
                if (line.find_first_not_of(" \t\r") != std::string::npos and line.find("Runtime error occurred") == std::string::npos)
                    return line;
                if (start == 0)
                    break;
                end = start - 1;
            }
            return "";
        }

        int countMarkers(const std::string& text)
        {
            int count = 0;
            for (const char* marker : {"<!-- visual:", "<!-- number:"})
                for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + 1))
                    ++count;
            return count;
        }

        bool inside(float x, float y, float rx, float ry, float rw, float rh)
        {
            return x >= rx and x < rx + rw and y >= ry and y < ry + rh;
        }
    }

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

        auto made = makeTextEditor(ecsRef, FilesW, TopH + StripH, width - FilesW, height - TopH - StripH - StatusH - LogH, "");
        made.get<PositionComponent>()->setZ(10.0f);
        editorId = made.entity.id;

        // The Ideas screen's fields and the draft instructions: one line each, hidden until shown
        for (_unique_id* field : {&daysField, &directionField, &addField, &noteField})
        {
            auto f = makeTextEditor(ecsRef, 0.0f, 0.0f, 100.0f, 30.0f, "");
            f.get<PositionComponent>()->setZ(10.0f);
            f.get<PositionComponent>()->setVisible(false);
            f.get<TextEditorComponent>()->singleLine = true;
            f.get<TextEditorComponent>()->showLineNumbers = false;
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
            ecsRef->sendEvent(OnFocus{editorId});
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
        }

        if (needsLayout)
            layout();
    }

    void WriterSystem::onShutdown()
    {
        auto e = editor();
        if (not e or not hasOpen or not open.editable or not e->dirty())
            return;
        if (save())
            return;
        // Changed on disk while it was edited: the author's text kept beside it
        const std::string kept = open.path + ".unsaved";
        if (writeFile(kept, e->text()))
            std::cerr << "writer: " << open.path << " changed on disk; your unsaved text is in " << kept << std::endl;
        else
            std::cerr << "writer: could not save your text of " << open.path << std::endl;
    }

    // ------------------------------------------------------------------------------- articles and files

    void WriterSystem::loadArticles()
    {
        auto result = runner->query({"articles", "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        auto parsed = json ? parseArticles(*json) : std::nullopt;
        if (not parsed)
        {
            addLog("articles: " + lastLineOf(result.out + result.err), LogKind::Failed);
            return;
        }
        articles = *parsed;
        if (articles.empty())
        {
            addLog("no article yet: plan one from the Ideas screen", LogKind::Plain);
            return;
        }

        std::string wanted = articles.front().slug;
        if (const char* chosen = std::getenv("WRITER_ARTICLE"))
            for (const auto& a : articles)
                if (a.slug == chosen)
                    wanted = a.slug;
        openArticle(wanted);
    }

    void WriterSystem::openArticle(const std::string& wanted)
    {
        if (not save())
            return;
        slug = wanted;
        closeInstructions();
        // A command still running (it may be another article's) stays shown and keeps the buttons off
        const bool busy = app.busy;
        const std::vector<std::string> running = app.runningArgs;
        app = AppState();
        app.busy = busy;
        app.runningArgs = running;
        hasOpen = false;
        open = FileEntry();
        if (auto e = editor())
        {
            e->setText("");
            e->readOnly = true;
        }
        refreshState();
        if (not app.article)
        {
            // Its plan cannot be read: open it, to fix it
            openRel("plan.md");
            return;
        }

        // Open what the next step is about, else the plan
        Screen screen = buildScreen(app);
        std::string rel = "plan.md";
        const int n = app.article->next.n;
        for (const auto& chip : screen.chips)
            if (n > 0 and chip.label.rfind(std::to_string(n) + ". ", 0) == 0 and not chip.opens.empty())
                rel = chip.opens;
        openRel(rel);
    }

    void WriterSystem::refreshState()
    {
        if (slug.empty())
            return;
        auto result = runner->query({"state", slug});
        applyQuery(app, result.code, result.out + result.err);
        if (not app.stateError.empty() and app.stateError != lastStateError)
            addLog("state of " + slug + ": " + app.stateError, LogKind::Failed);
        lastStateError = app.stateError;
        if (app.article)
            files = articleFiles(paths.writer, *app.article);
        needsLayout = true;
    }

    void WriterSystem::openRel(const std::string& rel)
    {
        if (rel.empty())
            return;
        if (rel == "posts")
        {
            openPosts();
            return;
        }
        for (const auto& f : files)
            if (f.rel == rel)
            {
                openEntry(f);
                return;
            }

        // The published article (absolute, or under the site), or a file not listed
        FileEntry entry;
        if (app.article and app.article->published and rel == app.article->publishedPath)
        {
            entry.kind = FileKind::Published;
            entry.path = rel[0] == '/' ? rel : paths.site + "/" + rel;
            entry.label = "published";
        }
        else
        {
            entry.kind = FileKind::Plan;
            entry.path = articleDir() + "/" + rel;
            entry.rel = rel;
            entry.label = rel;
        }
        entry.editable = isEditable(entry.kind) and readFile(entry.path).has_value();
        openEntry(entry);
    }

    void WriterSystem::openEntry(const FileEntry& entry, const std::optional<std::string>& given)
    {
        auto e = editor();
        if (not e)
            return;
        if (hasOpen and open.path == entry.path and open.kind == entry.kind and not given)
            return;
        // Unsaved edits that cannot be saved (changed on disk: the bar asks) keep the file open
        if (not save())
            return;

        std::string text;
        if (given)
            text = *given;
        else if (auto read = readFile(entry.path))
            text = *read;
        else
            addLog("cannot read " + entry.path, LogKind::Failed);

        e->setText(text);
        e->readOnly = not entry.editable;
        e->needsRefresh = true;
        open = entry;
        hasOpen = true;
        known = text;
        savedDuringCommand = false;
        markers = countMarkers(text);
        app.openPath = entry.rel;
        autosave.saved();
        diskBar = false;
        needsLayout = true;
    }

    // The posts the tool prepared, from record.json, as a page to read
    void WriterSystem::openPosts()
    {
        std::string page = "# Posts\n\n";
        auto record = readFile(articleDir() + "/record.json");
        Json json = record ? Json::parse(*record, nullptr, false) : Json();
        if (json.is_object() and json.contains("posts") and json["posts"].is_array())
        {
            for (const auto& post : json["posts"])
            {
                if (not post.is_object())
                    continue;
                page += "## " + post.value("platform", std::string("?")) + " — " + post.value("where", std::string()) + "\n\n";
                const std::string title = post.value("title", std::string());
                if (not title.empty())
                    page += "**" + title + "**\n\n";
                page += post.value("text", std::string()) + "\n\n";
            }
        }
        else
            page += "No post yet.\n";

        FileEntry entry;
        entry.kind = FileKind::Posts;
        entry.path = articleDir() + "/record.json#posts";
        entry.rel = "posts";
        entry.label = "posts";
        entry.editable = false;
        openEntry(entry, page);
    }

    bool WriterSystem::save()
    {
        auto e = editor();
        if (not e or not hasOpen or not open.editable or not e->dirty())
            return true;

        // Changed on disk since it was read: never written over unasked, the bar asks
        auto onDisk = readFile(open.path);
        if (onDisk and *onDisk != known)
        {
            diskBar = true;
            needsLayout = true;
            return false;
        }

        const std::string text = e->text();
        if (not writeFile(open.path, text))
        {
            addLog("could not save " + open.path, LogKind::Failed);
            return false;
        }
        known = text;
        e->markSaved();
        autosave.saved();
        if (app.busy)
            savedDuringCommand = true;
        // A saved chapter can change the next step (write → mine, a stitch due again)
        if (open.kind == FileKind::Kept or open.kind == FileKind::Plan)
            refreshState();
        needsLayout = true;
        return true;
    }

    void WriterSystem::checkDisk()
    {
        auto e = editor();
        if (not e or not hasOpen or open.kind == FileKind::Posts or diskBar)
            return;
        auto onDisk = readFile(open.path);
        switch (diskVerdict(known, onDisk, e->dirty(), savedDuringCommand))
        {
            case DiskVerdict::Same:
                break;
            case DiskVerdict::Reload:
                e->setText(*onDisk);
                known = *onDisk;
                markers = countMarkers(known);
                needsLayout = true;
                break;
            case DiskVerdict::Ask:
                diskBar = true;
                needsLayout = true;
                break;
        }
    }

    // ------------------------------------------------------------------------------- commands

    void WriterSystem::requestRun(const std::vector<std::string>& args, const std::string& question)
    {
        if (runner->busy() or args.empty())
            return;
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
        ecsRef->sendEvent(OnFocus{mode == Mode::Ideas ? directionField : editorId});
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
        if (command == "ideas" or command == "idea" or command == "decline" or command == "plan")
        {
            loadIdeas();
            reloadArticles();
            if (command == "plan" and not event.failed and event.args.size() >= 2)
                for (const auto& idea : ideas)
                    if (std::to_string(idea.id) == event.args[1] and not idea.slug.empty())
                    {
                        showMode(Mode::Article);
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
        refocus = not (event.id == editorId or event.id == daysField or event.id == directionField or event.id == addField or event.id == noteField);
        if (not refocus)
            typingField = event.id;
    }

    void WriterSystem::onEvent(const OnSDLMouseWheel& event)
    {
        if (mode == Mode::Ideas)
        {
            const float visible = height - TopH - StripH - LogH - 56.0f;
            ideasScroll = std::clamp(ideasScroll - static_cast<float>(event.y) * 40.0f, 0.0f, std::max(0.0f, ideasContent - visible + 16.0f));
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
        if (event.id != editorId)
            return;
        autosave.edited(nowMs());
        if (auto e = editor())
            markers = countMarkers(e->text());
        needsLayout = true;
    }

    void WriterSystem::onEvent(const TextEditorSaveRequested& event)
    {
        if (event.id == editorId)
            save();
    }

    void WriterSystem::onEvent(const TextEditorSubmitted& event)
    {
        if (event.id == noteField)
            startDraft();
        else if (event.id == addField)
            addIdea();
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
        layoutStrip(TopH, StripH);
        const float y0 = TopH + StripH;
        const float y1 = std::max(y0 + 80.0f, height - LogH);
        if (mode == Mode::Article)
        {
            layoutFiles(y0, y1);
            layoutEditor(y0, y1);
        }
        else
            layoutIdeas(y0, y1);
        layoutLog(y1, height);

        // The menu over everything, and a click outside it closes it
        if (menuOpen)
        {
            hit(0.0f, 0.0f, width, height, [this]() { menuOpen = false; });
            layoutMenu();
        }

        if (not painter.end())
            needsLayout = true;
    }

    void WriterSystem::layoutTop(float y, float h)
    {
        painter.rect("top.bg", 0.0f, y, width, h, Bar, 1.0f);
        const float lh = painter.lineHeight("ui-bold");
        const std::string title = app.article ? app.article->title : (slug.empty() ? "Writer" : slug);
        const std::string shown = painter.fit(title, width * 0.5f - 32.0f, "ui-bold");
        painter.text("top.title", 16.0f, y + (h - lh) * 0.5f, shown, Ink, 3.0f, "ui-bold");
        hit(0.0f, y, 16.0f + painter.width(shown, "ui-bold") + 16.0f, h, [this]() { menuOpen = not menuOpen; });

        const float bw = 110.0f, bh = 28.0f;
        button("top.ideas", width - 16.0f - bw, y + (h - bh) * 0.5f, bw, bh, mode == Mode::Ideas ? "Article" : "Ideas", true,
               [this]() { showMode(mode == Mode::Ideas ? Mode::Article : Mode::Ideas); });
        button("top.preview", width - 16.0f - 2.0f * bw - 8.0f, y + (h - bh) * 0.5f, bw, bh, "Preview", app.article.has_value(),
               [this]() { openPreview(); });
    }

    void WriterSystem::layoutStrip(float y, float h)
    {
        painter.rect("strip.bg", 0.0f, y, width, h, Panel, 1.0f);
        const float bh = 32.0f;
        const float by = y + 8.0f;

        if (instructions)
        {
            // The question above, the field and the buttons under it
            painter.rect("note.bg", 0.0f, y, width, h, AmberDark, 4.0f);
            const float slh = painter.lineHeight("ui", Painter::SmallScale);
            painter.text("note.question", 16.0f, y + 4.0f, painter.fit(instructions->question, width - 32.0f, "ui", Painter::SmallScale), Ink, 5.0f, "ui", Painter::SmallScale);
            const float fy = y + 4.0f + slh + 4.0f;
            const float fh = std::max(24.0f, y + h - 6.0f - fy);
            const float buttonsW = 100.0f + 8.0f + 100.0f;
            placeField(noteField, 16.0f, fy, width - 32.0f - buttonsW - 12.0f, fh);
            button("note.draft", width - 16.0f - buttonsW, fy, 100.0f, fh, "Draft", true, [this]() { startDraft(); }, 5.0f);
            button("note.cancel", width - 16.0f - 100.0f, fy, 100.0f, fh, "Cancel", true, [this]() { closeInstructions(); }, 5.0f);
            return;
        }

        if (confirm)
        {
            painter.rect("confirm.bg", 0.0f, y, width, h, AmberDark, 4.0f);
            const float lh = painter.lineHeight();
            painter.text("confirm.question", 16.0f, by + (bh - lh) * 0.5f, painter.fit(confirm->question, width - 300.0f), Ink, 5.0f);
            button("confirm.yes", width - 16.0f - 220.0f, by, 100.0f, bh, "Yes", true, [this]() {
                auto args = confirm->args;
                confirm.reset();
                run(args);
            }, 5.0f);
            button("confirm.no", width - 16.0f - 110.0f, by, 110.0f, bh, "Cancel", true, [this]() { confirm.reset(); }, 5.0f);
            return;
        }

        if (not app.article)
            return;
        Screen screen = buildScreen(app);

        const float mainW = 280.0f;
        const float mainX = width - 16.0f - mainW;
        button("strip.main", mainX, by, mainW, bh, screen.main.label, screen.main.enabled, [this, args = screen.main.args, ask = screen.main.confirm]() { requestRun(args, ask); });
        if (not screen.main.enabled and not screen.main.reason.empty())
        {
            const std::string reason = painter.fit(screen.main.reason, mainW, "ui", Painter::SmallScale);
            painter.text("strip.reason", mainX + (mainW - painter.width(reason, "ui", Painter::SmallScale)) * 0.5f, by + bh + 3.0f, reason, Dim, 3.0f, "ui", Painter::SmallScale);
        }

        float chipsEnd = mainX - 12.0f;
        if (screen.keepDraft.enabled)
        {
            const float keepW = 150.0f;
            button("strip.keep", mainX - 12.0f - keepW, by, keepW, bh, screen.keepDraft.label, true,
                   [this, args = screen.keepDraft.args, ask = screen.keepDraft.confirm]() { requestRun(args, ask); });
            chipsEnd = mainX - 24.0f - keepW;
        }

        const float gap = 6.0f;
        const size_t n = screen.chips.size();
        const float chipW = n > 0 ? std::max(24.0f, (chipsEnd - 16.0f - gap * static_cast<float>(n - 1)) / static_cast<float>(n)) : 0.0f;
        const float lh = painter.lineHeight("ui", Painter::SmallScale);
        for (size_t i = 0; i < n; ++i)
        {
            const Chip& chip = screen.chips[i];
            const std::string key = "chip." + std::to_string(i);
            const float x = 16.0f + static_cast<float>(i) * (chipW + gap);
            Colour fill = Grey, ink = Ink;
            switch (chip.kind)
            {
                case ChipKind::Done: fill = Green; break;
                case ChipKind::Running: fill = Blue; break;
                case ChipKind::Todo: fill = Grey; ink = Dim; break;
                case ChipKind::Author: fill = AmberDark; ink = Amber; break;
            }
            if (chip.kind == ChipKind::Author)
            {
                painter.rect(key + ".edge", x, by, chipW, bh, Amber, 2.0f);
                painter.rect(key + ".bg", x + 2.0f, by + 2.0f, chipW - 4.0f, bh - 4.0f, fill, 2.5f);
            }
            else
                painter.rect(key + ".bg", x, by, chipW, bh, fill, 2.0f);
            painter.text(key + ".label", x + 6.0f, by + (bh - lh) * 0.5f, painter.fit(chip.label, chipW - 12.0f, "ui", Painter::SmallScale), ink, 3.0f, "ui", Painter::SmallScale);
            if (not chip.opens.empty())
                hit(x, by, chipW, bh, [this, rel = chip.opens]() { openRel(rel); });
        }
    }

    void WriterSystem::layoutFiles(float y0, float y1)
    {
        painter.rect("files.bg", 0.0f, y0, FilesW, y1 - y0, Panel, 1.0f);
        if (not app.article)
            return;

        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float rowH = lh + 8.0f;
        float y = y0 + 8.0f - filesScroll;
        int row = 0;
        const bool idle = not app.busy;

        // A row shows only inside the panel: rows scrolled out are left unplaced (emptied)
        auto visible = [&](float top, float h) { return top >= y0 and top + h <= y1; };

        auto fileRow = [&](const FileEntry& f, float indent) {
            const std::string key = "files.row." + std::to_string(row++);
            if (visible(y, rowH))
            {
                const bool isOpen = hasOpen and open.path == f.path;
                if (isOpen)
                    painter.rect(key + ".sel", 0.0f, y, FilesW, rowH, Selected, 2.0f);
                std::string label = f.label;
                if (f.kind == FileKind::Kept)
                    for (const auto& c : app.article->chapters)
                        if (c.n == f.chapter and not c.kept.empty())
                            label += c.kept == "mine" ? "  · yours" : "  · kept from " + c.kept;
                painter.text(key, 16.0f + indent, y + 4.0f, painter.fit(label, FilesW - 24.0f - indent), f.editable ? Ink : Dim, 3.0f);
                hit(0.0f, y, FilesW, rowH, [this, f]() { openEntry(f); });
            }
            y += rowH;
        };

        for (const auto& f : files)
            if (f.kind == FileKind::Plan)
                fileRow(f, 0.0f);

        for (const auto& c : app.article->chapters)
        {
            const std::string key = "files.ch." + std::to_string(c.n);
            y += 6.0f;
            if (visible(y, rowH))
                painter.text(key + ".title", 16.0f, y + 4.0f, painter.fit(std::to_string(c.n) + ". " + c.title, FilesW - 24.0f, "ui-bold"), Dim, 3.0f, "ui-bold");
            y += rowH;

            // The chapter's links, wrapped to a second line when they do not fit the panel
            struct Link { std::string name, label; bool enabled; std::function<void()> action; };
            std::vector<Link> links;
            if (not c.hasKept)
                links.push_back({"mine", "Write my own", true, [this, n = c.n]() {
                    writeMyOwn(paths.writer, slug, n);
                    refreshState();
                    openRel("chapters/" + twoDigits(n) + ".md");
                }});
            if (not c.drafts.empty())
                links.push_back({"redraft", "Redraft", idle, [this, n = c.n]() { requestRun({"draft", slug, std::to_string(n), "--again"}, ""); }});
            links.push_back({"code", c.hasCode ? "Code again" : "Find code", idle, [this, n = c.n]() { requestRun({"code", slug, std::to_string(n)}, ""); }});

            float x = 28.0f;
            for (auto& l : links)
            {
                const float w = painter.width(l.label, "ui", Painter::SmallScale);
                if (x > 28.0f and x + w > FilesW - 8.0f)
                {
                    x = 28.0f;
                    y += slh + 4.0f;
                }
                float advance = 0.0f;
                if (visible(y, slh + 6.0f))
                    link(key + "." + l.name, x, y, l.label, l.enabled, l.action, &advance);
                else
                    advance = w + 12.0f;
                x += advance;
            }
            y += slh + 8.0f;

            for (const auto& f : files)
                if (f.chapter == c.n and (f.kind == FileKind::Kept or f.kind == FileKind::Draft or f.kind == FileKind::Code))
                    fileRow(f, 12.0f);
        }

        y += 6.0f;
        if (visible(y, rowH))
            painter.text("files.writer", 16.0f, y + 4.0f, "Writer", Dim, 3.0f, "ui-bold");
        y += rowH;
        for (const auto& f : files)
            if (f.kind == FileKind::Writer)
                fileRow(f, 12.0f);

        filesContent = y + filesScroll - y0;
    }

    void WriterSystem::layoutEditor(float y0, float y1)
    {
        float top = y0;
        const float lh = painter.lineHeight();
        if (diskBar)
        {
            painter.rect("disk.bg", FilesW, y0, width - FilesW, BarH, AmberDark, 4.0f);
            painter.text("disk.text", FilesW + 12.0f, y0 + (BarH - lh) * 0.5f, "Changed on disk:", Ink, 5.0f);
            const float x = FilesW + 12.0f + painter.width("Changed on disk:") + 12.0f;
            button("disk.reload", x, y0 + 3.0f, 90.0f, BarH - 6.0f, "Reload", true, [this]() {
                if (auto e = editor())
                    if (auto onDisk = readFile(open.path))
                    {
                        e->setText(*onDisk);
                        known = *onDisk;
                        markers = countMarkers(known);
                    }
                diskBar = false;
            }, 5.0f);
            button("disk.keep", x + 100.0f, y0 + 3.0f, 110.0f, BarH - 6.0f, "Keep mine", true, [this]() {
                // What is on disk now counts as seen: the author's text goes over it, now when it
                // has nothing unsaved (saved during a command that then wrote the file), else at the next save
                if (auto onDisk = readFile(open.path))
                    known = *onDisk;
                diskBar = false;
                if (auto e = editor(); e and not e->dirty() and open.editable and writeFile(open.path, e->text()))
                    known = e->text();
            }, 5.0f);
            top += BarH;
        }

        if (auto ent = ecsRef->getEntity(editorId))
        {
            auto pos = ent->get<PositionComponent>();
            const float h = std::max(40.0f, y1 - StatusH - top);
            if (pos->x != FilesW) pos->setX(FilesW);
            if (pos->y != top) pos->setY(top);
            if (pos->width != width - FilesW) pos->setWidth(width - FilesW);
            if (pos->height != h) pos->setHeight(h);
        }

        // The status line
        const float sy = y1 - StatusH;
        painter.rect("status.bg", FilesW, sy, width - FilesW, StatusH, Bar, 1.0f);
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        std::string status;
        if (hoverTitle)
            status = "engine " + paths.engine + " · site " + paths.site;
        else if (hasOpen)
        {
            auto e = editor();
            const bool dirty = e and e->dirty();
            status = open.label + " · ";
            if (open.kind == FileKind::Draft)
                status += "read-only: keep this draft to edit it";
            else if (not open.editable)
                status += "read-only";
            else
                status += dirty ? "unsaved" : "saved";
            if (markers > 0)
                status += " · " + std::to_string(markers) + (markers == 1 ? " marker left" : " markers left");
            status += " · line " + std::to_string(cursorLine + 1);
        }
        painter.text("status.text", FilesW + 12.0f, sy + (StatusH - slh) * 0.5f, painter.fit(status, (width - FilesW) * 0.6f, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
        if (not app.stateError.empty())
        {
            const std::string error = painter.fit(app.stateError, (width - FilesW) * 0.38f, "ui", Painter::SmallScale);
            painter.text("status.error", width - 12.0f - painter.width(error, "ui", Painter::SmallScale), sy + (StatusH - slh) * 0.5f, error, Red, 3.0f, "ui", Painter::SmallScale);
        }
    }

    void WriterSystem::layoutLog(float y0, float y1)
    {
        painter.rect("log.bg", 0.0f, y0, width, y1 - y0, Background, 1.0f);
        painter.rect("log.edge", 0.0f, y0, width, 1.0f, Grey, 1.5f);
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

    void WriterSystem::reloadArticles()
    {
        auto result = runner->query({"articles", "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        if (auto parsed = json ? parseArticles(*json) : std::nullopt)
            articles = *parsed;
        needsLayout = true;
    }

    void WriterSystem::showMode(Mode next)
    {
        if (next == mode)
            return;
        if (next == Mode::Ideas and not save())
            return;
        closeInstructions();
        mode = next;
        menuOpen = false;
        const bool ideasShown = mode == Mode::Ideas;
        if (auto ent = ecsRef->getEntity(editorId))
            ent->get<PositionComponent>()->setVisible(not ideasShown);
        for (_unique_id field : {daysField, directionField, addField})
            if (auto ent = ecsRef->getEntity(field))
                ent->get<PositionComponent>()->setVisible(ideasShown);
        ecsRef->sendEvent(OnFocus{ideasShown ? directionField : editorId});
        if (ideasShown)
            loadIdeas();
        needsLayout = true;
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

    void WriterSystem::openPreview()
    {
        if (not app.article)
            return;
        save();
        const std::string draft = hasOpen ? draftParam(open) : "";
        preview->open(previewUrl(slug, draft));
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
